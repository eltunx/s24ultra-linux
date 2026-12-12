#define _GNU_SOURCE
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <sys/mount.h>
#include <linux/fs.h>
#include <linux/fscrypt.h>
#include <linux/loop.h>
#include <linux/magic.h>
#include <linux/reboot.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "e3q-build-config.h"

#define RELEASE E3Q_KERNEL_RELEASE
#ifndef SYS_CLASS_BLOCK
#define SYS_CLASS_BLOCK "/sys/class/block"
#endif
#define DATA_MOUNT "/mnt/android-data"
#define IMAGE_PATH DATA_MOUNT "/" E3Q_ROOTFS_IMAGE_RELATIVE
#define STAGE_DIR DATA_MOUNT "/" E3Q_STAGE_DIR_RELATIVE
#define STAGE_LOG_PATH STAGE_DIR "/pid1-stage.log"
#define ROOT_MOUNT "/mnt/linux-root"
#define ROOTFS_MARKER E3Q_ROOTFS_MARKER
#define EXPECTED_UUID_BYTES E3Q_ROOTFS_UUID_BYTES

static int stage_fd = -1;
static bool userdata_mount_active;
static char userdata_disk_name[NAME_MAX + 1];
static char userdata_part_name[NAME_MAX + 1];
static char userdata_disk_path[PATH_MAX];
static char userdata_part_path[PATH_MAX];
static char userdata_disk_uevent[PATH_MAX];
static char userdata_part_uevent[PATH_MAX];
static char userdata_disk_dev[PATH_MAX];
static char userdata_part_dev[PATH_MAX];

static int ensure_dir(const char *path, mode_t mode);

static int write_all(int fd, const char *buffer, size_t length)
{
	while (length) {
		ssize_t done = write(fd, buffer, length);
		if (done < 0 && errno == EINTR)
			continue;
		if (done <= 0)
			return done == 0 ? (errno = EIO, -1) : -1;
		buffer += done;
		length -= (size_t)done;
	}
	return 0;
}

static void emit(const char *format, ...)
{
	char message[768];
	char kmsg[832];
	char staged[896];
	va_list ap;
	int n;
	int fd;

	va_start(ap, format);
	n = vsnprintf(message, sizeof(message), format, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n >= sizeof(message))
		n = (int)sizeof(message) - 1;
	(void)write_all(STDERR_FILENO, message, (size_t)n);
	(void)write_all(STDERR_FILENO, "\n", 1);
	if (stage_fd >= 0) {
		struct timespec now;
		if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
			int staged_n = snprintf(staged, sizeof(staged), "%" PRIu64 ".%09ld %.*s\n",
						(uint64_t)now.tv_sec, now.tv_nsec, n, message);
			if (staged_n > 0) {
				size_t staged_len = (size_t)staged_n < sizeof(staged) ?
					(size_t)staged_n : sizeof(staged) - 1;
				(void)write_all(stage_fd, staged, staged_len);
				(void)fdatasync(stage_fd);
			}
		}
	}
	fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return;
	n = snprintf(kmsg, sizeof(kmsg), "<6>e3q-arch-pid1-r3g: %.*s\n", n,
		     message);
	if (n > 0) {
		size_t length = (size_t)n < sizeof(kmsg) ? (size_t)n : sizeof(kmsg) - 1;
		(void)write_all(fd, kmsg, length);
	}
	close(fd);
}

static void stage_note(const char *format, ...)
{
	char message[768];
	char line[896];
	struct timespec now;
	va_list ap;
	int n;
	int line_n;

	if (stage_fd < 0)
		return;
	va_start(ap, format);
	n = vsnprintf(message, sizeof(message), format, ap);
	va_end(ap);
	if (n < 0)
		return;
	if ((size_t)n >= sizeof(message))
		n = (int)sizeof(message) - 1;
	if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
		return;
	line_n = snprintf(line, sizeof(line), "%" PRIu64 ".%09ld %.*s\n",
			  (uint64_t)now.tv_sec, now.tv_nsec, n, message);
	if (line_n <= 0)
		return;
	if ((size_t)line_n >= sizeof(line))
		line_n = (int)sizeof(line) - 1;
	(void)write_all(stage_fd, line, (size_t)line_n);
}

static int open_stage_log(void)
{
	struct stat st;
	int fd;
	if (ensure_dir(STAGE_DIR, 0700) != 0)
		return -1;
	fd = open(STAGE_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC |
		  O_NOFOLLOW, 0600);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
	    st.st_gid != 0 || st.st_nlink != 1 || fchmod(fd, 0600) != 0) {
		int saved = errno ? errno : EINVAL;
		close(fd);
		errno = saved;
		return -1;
	}
	if (fsync(fd) != 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}
	stage_fd = fd;
	return 0;
}

static void redirect_console(void)
{
	int fd = open("/dev/console", O_RDWR | O_CLOEXEC);
	int target;
	if (fd < 0)
		return;
	for (target = STDIN_FILENO; target <= STDERR_FILENO; target++)
		(void)dup2(fd, target);
	if (fd > STDERR_FILENO)
		close(fd);
}

static int mount_type(const char *path, long expected)
{
	struct statfs st;
	if (statfs(path, &st) != 0)
		return -1;
	return (long)st.f_type == expected ? 1 : 0;
}

/* mountinfo, unlike statfs(2), distinguishes tmpfs-backed rootfs from
 * devtmpfs even though both use TMPFS_MAGIC. Returns 1 for the requested
 * filesystem mounted at target, 0 if target is not a mountpoint, 2 if it is
 * mounted with a different filesystem, and -1 on read/parse failure. */
static int mountinfo_type_at(const char *mountinfo_path, const char *target,
			     const char *expected_type)
{
	FILE *f = fopen(mountinfo_path, "re");
	char *line = NULL;
	size_t capacity = 0;
	ssize_t length;
	int saw_expected = 0;
	int saw_other = 0;
	int result;
	int saved = 0;

	if (!f)
		return -1;
	while ((length = getline(&line, &capacity, f)) >= 0) {
		char *separator = strstr(line, " - ");
		char *save = NULL;
		char *token;
		char *mountpoint = NULL;
		char *filesystem;
		int field;

		(void)length;
		if (!separator)
			continue;
		*separator = '\0';
		field = 0;
		for (token = strtok_r(line, " ", &save); token;
		     token = strtok_r(NULL, " ", &save)) {
			if (field == 4) {
				mountpoint = token;
				break;
			}
			field++;
		}
		if (!mountpoint || strcmp(mountpoint, target) != 0)
			continue;
		filesystem = separator + 3;
		while (*filesystem == ' ' || *filesystem == '\t')
			filesystem++;
		filesystem[strcspn(filesystem, " \t\r\n")] = '\0';
		if (strcmp(filesystem, expected_type) == 0)
			saw_expected = 1;
		else
			saw_other = 1;
	}
	result = saw_other ? 2 : saw_expected ? 1 : 0;
	if (ferror(f)) {
		saved = errno ? errno : EIO;
		result = -1;
	}
	free(line);
	if (fclose(f) != 0 && result >= 0) {
		saved = errno;
		result = -1;
	}
	if (result < 0)
		errno = saved ? saved : EIO;
	return result;
}

static int ensure_devtmpfs(void)
{
	int mounted = mountinfo_type_at("/proc/self/mountinfo", "/dev",
					"devtmpfs");

	if (mounted == 1)
		return 0;
	if (mounted == 2)
		return errno = EBUSY, -1;
	if (mounted < 0)
		return -1;
	if (mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID,
		  "mode=0755") != 0)
		return -1;
	if (mountinfo_type_at("/proc/self/mountinfo", "/dev", "devtmpfs") != 1)
		return errno = EINVAL, -1;
	return 0;
}

static int ensure_dir(const char *path, mode_t mode)
{
	struct stat st;
	if (stat(path, &st) == 0)
		return S_ISDIR(st.st_mode) ? 0 : (errno = ENOTDIR, -1);
	if (errno != ENOENT)
		return -1;
	if (mkdir(path, mode) != 0 && errno != EEXIST)
		return -1;
	if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))
		return errno = ENOTDIR, -1;
	return 0;
}

static int ensure_fs(const char *source, const char *target, const char *type,
		     long magic, unsigned long flags, const char *options)
{
	int mounted = mount_type(target, magic);
	if (mounted == 1)
		return 0;
	if (mounted < 0 && errno != ENOENT)
		return -1;
	if (mount(source, target, type, flags, options) != 0)
		return -1;
	if (mount_type(target, magic) != 1)
		return errno = EINVAL, -1;
	return 0;
}

static int read_trimmed(const char *path, char *out, size_t capacity)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;
	size_t first = 0;
	if (fd < 0)
		return -1;
	n = read(fd, out, capacity - 1);
	if (n < 0) {
		int saved = errno;
		close(fd);
		errno = saved;
		return -1;
	}
	close(fd);
	out[n] = '\0';
	while (out[first] == ' ' || out[first] == '\t' || out[first] == '\r' ||
	       out[first] == '\n')
		first++;
	if (first)
		memmove(out, out + first, strlen(out + first) + 1);
	while (strlen(out) && (out[strlen(out)-1] == ' ' ||
	       out[strlen(out)-1] == '\t' || out[strlen(out)-1] == '\r' ||
	       out[strlen(out)-1] == '\n'))
		out[strlen(out)-1] = '\0';
	return 0;
}

static int read_u64(const char *path, uint64_t *value)
{
	char text[64];
	char *end;
	unsigned long long parsed;
	if (read_trimmed(path, text, sizeof(text)) != 0)
		return -1;
	if (!text[0] || text[0] == '-' || text[0] == '+')
		return errno = EINVAL, -1;
	errno = 0;
	parsed = strtoull(text, &end, 10);
	if (errno || end == text || *end)
		return errno = EINVAL, -1;
	*value = (uint64_t)parsed;
	return 0;
}

static bool valid_logical_block_size(uint64_t bytes)
{
	return bytes >= 512 && bytes <= 65536 && (bytes & (bytes - 1)) == 0;
}

static bool has_display_token(const char *text)
{
	return strcasestr(text, "drm") || strcasestr(text, "dsi") ||
		strcasestr(text, "panel") || strcasestr(text, "dpu") ||
		strcasestr(text, "mdss");
}

static void record_display_sysfs_state(void)
{
	DIR *dir;
	struct dirent *entry;
	unsigned int connectors = 0;
	unsigned int devices = 0;

	dir = opendir("/sys/class/drm");
	if (!dir) {
		stage_note("DISPLAY_DRM_ENUM_FAIL errno=%d", errno);
	} else {
		while ((entry = readdir(dir)) != NULL) {
			char path[PATH_MAX];
			char status_path[PATH_MAX];
			char enabled_path[PATH_MAX];
			char status[64] = "unavailable";
			char enabled[64] = "unavailable";
			int n;

			if (entry->d_name[0] == '.' ||
			    (strncmp(entry->d_name, "card", 4) != 0 &&
			     strncmp(entry->d_name, "renderD", 7) != 0))
				continue;
			n = snprintf(path, sizeof(path), "/sys/class/drm/%s", entry->d_name);
			if (n < 0 || (size_t)n >= sizeof(path))
				continue;
			n = snprintf(status_path, sizeof(status_path), "%s/status", path);
			if (n > 0 && (size_t)n < sizeof(status_path))
				(void)read_trimmed(status_path, status, sizeof(status));
			n = snprintf(enabled_path, sizeof(enabled_path), "%s/enabled", path);
			if (n > 0 && (size_t)n < sizeof(enabled_path))
				(void)read_trimmed(enabled_path, enabled, sizeof(enabled));
			stage_note("DISPLAY_DRM_ENTRY name=%s status=%s enabled=%s",
				   entry->d_name, status, enabled);
			connectors++;
		}
		closedir(dir);
		stage_note("DISPLAY_DRM_ENUM_DONE entries=%u", connectors);
	}

	dir = opendir("/sys/bus/platform/devices");
	if (!dir) {
		stage_note("DISPLAY_PLATFORM_ENUM_FAIL errno=%d", errno);
		return;
	}
	while ((entry = readdir(dir)) != NULL) {
		char path[PATH_MAX];
		char driver_path[PATH_MAX];
		char driver[PATH_MAX];
		ssize_t length;
		int n;

		if (entry->d_name[0] == '.' || !has_display_token(entry->d_name))
			continue;
		n = snprintf(path, sizeof(path), "/sys/bus/platform/devices/%s",
			     entry->d_name);
		if (n < 0 || (size_t)n >= sizeof(path))
			continue;
		n = snprintf(driver_path, sizeof(driver_path), "%s/driver", path);
		if (n < 0 || (size_t)n >= sizeof(driver_path))
			continue;
		length = readlink(driver_path, driver, sizeof(driver) - 1);
		if (length < 0)
			snprintf(driver, sizeof(driver), "unbound");
		else
			driver[length] = '\0';
		stage_note("DISPLAY_PLATFORM_DEVICE name=%s driver=%s",
			   entry->d_name, driver);
		devices++;
	}
	closedir(dir);
	stage_note("DISPLAY_PLATFORM_ENUM_DONE devices=%u", devices);
}

static void record_display_kernel_log(void)
{
	long requested;
	long count;
	char *buffer;
	char *line;
	char *end;
	unsigned int matches = 0;
	unsigned int total = 0;

	requested = syscall(SYS_syslog, 10, NULL, 0);
	if (requested <= 0) {
		stage_note("DISPLAY_KMSG_SIZE_FAIL errno=%d result=%ld", errno,
			   requested);
		return;
	}
	if (requested > 8 * 1024 * 1024)
		requested = 8 * 1024 * 1024;
	buffer = calloc((size_t)requested + 1, 1);
	if (!buffer) {
		stage_note("DISPLAY_KMSG_ALLOC_FAIL bytes=%ld errno=%d", requested,
			   errno);
		return;
	}
	count = syscall(SYS_syslog, 3, buffer, requested);
	if (count < 0) {
		stage_note("DISPLAY_KMSG_READ_FAIL errno=%d", errno);
		free(buffer);
		return;
	}
	if (count > requested)
		count = requested;
	buffer[count] = '\0';
	line = buffer;
	end = buffer + count;
	while (line < end && matches < 192) {
		char *newline = memchr(line, '\n', (size_t)(end - line));
		size_t length = newline ? (size_t)(newline - line) : (size_t)(end - line);
		char saved = line[length];
		line[length] = '\0';
		if (length && has_display_token(line)) {
			stage_note("DISPLAY_KMSG %.*s", (int)(length > 700 ? 700 : length),
				   line);
			matches++;
		}
		line[length] = saved;
		total++;
		line += length + (newline ? 1 : 0);
	}
	stage_note("DISPLAY_KMSG_CAPTURE bytes=%ld lines=%u matches=%u capped=%u",
		   count, total, matches, line < end);
	(void)fdatasync(stage_fd);
	free(buffer);
}

static void record_display_diagnostics(void)
{
	stage_note("DISPLAY_DIAGNOSTICS_BEGIN release=%s", RELEASE);
	record_display_sysfs_state();
	record_display_kernel_log();
	stage_note("DISPLAY_DIAGNOSTICS_END");
	(void)fdatasync(stage_fd);
}

static int has_line(const char *path, const char *expected)
{
	FILE *f = fopen(path, "re");
	char *line = NULL;
	size_t cap = 0;
	int found = 0;
	if (!f)
		return 0;
	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "\r\n")] = '\0';
		if (strcmp(line, expected) == 0) {
			found = 1;
			break;
		}
	}
	free(line);
	fclose(f);
	return found;
}

static int parse_dev(const char *path, unsigned int *maj, unsigned int *min)
{
	char text[64];
	char *colon;
	char *end;
	unsigned long a, b;
	if (read_trimmed(path, text, sizeof(text)) != 0)
		return -1;
	colon = strchr(text, ':');
	if (!colon)
		return errno = EINVAL, -1;
	*colon++ = '\0';
	errno = 0;
	a = strtoul(text, &end, 10);
	if (errno || *end)
		return errno = EINVAL, -1;
	b = strtoul(colon, &end, 10);
	if (errno || *end || a > UINT_MAX || b > UINT_MAX)
		return errno = EINVAL, -1;
	*maj = (unsigned int)a;
	*min = (unsigned int)b;
	return 0;
}

static int read_uevent_value(const char *path, const char *key,
                             char *out, size_t capacity)
{
    FILE *f = fopen(path, "re");
    char *line = NULL;
    size_t line_capacity = 0;
    size_t key_length = strlen(key);
    int found = 0;

    if (!f)
        return -1;
    errno = 0;
    while (getline(&line, &line_capacity, f) >= 0) {
        size_t length;
        if (strncmp(line, key, key_length) != 0)
            continue;
        line[strcspn(line, "\r\n")] = '\0';
        length = strlen(line + key_length);
        if (length >= capacity) {
            errno = ENAMETOOLONG;
            break;
        }
        memcpy(out, line + key_length, length + 1);
        found = 1;
        break;
    }
    free(line);
    fclose(f);
    if (!found && errno == 0)
        errno = ENOENT;
    return found ? 0 : -1;
}

static int sysfs_name_path(char *out, size_t capacity,
                           const char *name, const char *leaf)
{
    int n = snprintf(out, capacity, SYS_CLASS_BLOCK "/%s/%s", name, leaf);
    if (n < 0 || (size_t)n >= capacity)
        return errno = ENAMETOOLONG, -1;
    return 0;
}

static int parent_disk_name(const char *part_name, char *out, size_t capacity)
{
    char link_path[PATH_MAX];
    char resolved[PATH_MAX];
    char *slash;
    int n = snprintf(link_path, sizeof(link_path), SYS_CLASS_BLOCK "/%s",
                     part_name);
    if (n < 0 || (size_t)n >= sizeof(link_path))
        return errno = ENAMETOOLONG, -1;
    if (!realpath(link_path, resolved))
        return -1;
    slash = strrchr(resolved, '/');
    if (!slash)
        return errno = EINVAL, -1;
    *slash = '\0';
    slash = strrchr(resolved, '/');
    if (!slash || !slash[1])
        return errno = EINVAL, -1;
    if (strlen(slash + 1) >= capacity)
        return errno = ENAMETOOLONG, -1;
    strcpy(out, slash + 1);
    return 0;
}

static int read_disk_geometry(int fd, uint64_t *disk_bytes,
			      unsigned int *logical_block_size)
{
	char path[PATH_MAX];
	uint64_t sectors_512, logical_sysfs, ioctl_bytes;
	int ioctl_logical = 0;
	if (sysfs_name_path(path, sizeof(path), userdata_disk_name, "size") != 0 ||
	    read_u64(path, &sectors_512) != 0 || sectors_512 == 0 ||
	    sectors_512 > UINT64_MAX / UINT64_C(512))
		return errno = EINVAL, -1;
	if (sysfs_name_path(path, sizeof(path), userdata_disk_name,
			    "queue/logical_block_size") != 0 ||
	    read_u64(path, &logical_sysfs) != 0 || logical_sysfs > UINT_MAX ||
	    !valid_logical_block_size(logical_sysfs))
		return errno = EINVAL, -1;
	if (ioctl(fd, BLKGETSIZE64, &ioctl_bytes) != 0 ||
	    ioctl(fd, BLKSSZGET, &ioctl_logical) != 0)
		return -1;
	*disk_bytes = sectors_512 * UINT64_C(512);
	if (ioctl_bytes != *disk_bytes || ioctl_logical <= 0 ||
	    (uint64_t)ioctl_logical != logical_sysfs ||
	    *disk_bytes % logical_sysfs != 0)
		return errno = EINVAL, -1;
	*logical_block_size = (unsigned int)logical_sysfs;
	return 0;
}

static int read_partition_geometry(int fd, uint64_t disk_bytes,
				   unsigned int logical_block_size,
				   uint64_t *partition_bytes)
{
	char size_path[PATH_MAX], start_path[PATH_MAX];
	uint64_t disk_sectors, partition_sectors, start_sector, ioctl_bytes;
	if (sysfs_name_path(size_path, sizeof(size_path), userdata_part_name,
			    "size") != 0 ||
	    sysfs_name_path(start_path, sizeof(start_path), userdata_part_name,
			    "start") != 0 ||
	    read_u64(size_path, &partition_sectors) != 0 ||
	    read_u64(start_path, &start_sector) != 0 ||
	    disk_bytes % UINT64_C(512) != 0 || partition_sectors == 0 ||
	    partition_sectors > UINT64_MAX / UINT64_C(512) ||
	    start_sector > UINT64_MAX / UINT64_C(512))
		return errno = EINVAL, -1;
	disk_sectors = disk_bytes / UINT64_C(512);
	if (start_sector >= disk_sectors ||
	    partition_sectors > disk_sectors - start_sector)
		return errno = ERANGE, -1;
	*partition_bytes = partition_sectors * UINT64_C(512);
	if ((start_sector * UINT64_C(512)) % logical_block_size != 0 ||
	    *partition_bytes % logical_block_size != 0 ||
	    ioctl(fd, BLKGETSIZE64, &ioctl_bytes) != 0)
		return errno = EINVAL, -1;
	if (ioctl_bytes != *partition_bytes)
		return errno = EINVAL, -1;
	return 0;
}

static int disk_has_userdata_partition(const char *disk_name)
{
	DIR *dir;
	struct dirent *entry;
	char uevent[PATH_MAX], parent[NAME_MAX + 1];
	char devname[NAME_MAX + 1], part_name[128];
	unsigned int matches = 0;
	int result = 0;
	dir = opendir(SYS_CLASS_BLOCK);
	if (!dir)
		return -1;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.' ||
		    sysfs_name_path(uevent, sizeof(uevent), entry->d_name,
				    "uevent") != 0 ||
		    !has_line(uevent, "DEVTYPE=partition") ||
		    parent_disk_name(entry->d_name, parent, sizeof(parent)) != 0 ||
		    strcmp(parent, disk_name) != 0 ||
		    !has_line(uevent, "PARTNAME=userdata"))
			continue;
		if (read_uevent_value(uevent, "DEVNAME=", devname,
				     sizeof(devname)) != 0 ||
		    strcmp(devname, entry->d_name) != 0 ||
		    read_uevent_value(uevent, "PARTNAME=", part_name,
				     sizeof(part_name)) != 0 ||
		    strcmp(part_name, "userdata") != 0)
			continue;
		if (++matches > 1) {
			result = -1;
			break;
		}
	}
	closedir(dir);
	if (result == 0 && matches == 1)
		return 1;
	return result;
}

static int discover_userdata_disk(void)
{
	DIR *dir;
	struct dirent *entry;
	char uevent[PATH_MAX], size_path[PATH_MAX];
	char devname[NAME_MAX + 1];
	uint64_t sectors_512;
	unsigned int matches = 0;
	dir = opendir(SYS_CLASS_BLOCK);
	if (!dir)
		return -1;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.')
			continue;
		if (sysfs_name_path(uevent, sizeof(uevent), entry->d_name,
				    "uevent") != 0 ||
		    !has_line(uevent, "DEVTYPE=disk") ||
		    sysfs_name_path(size_path, sizeof(size_path), entry->d_name,
				    "size") != 0 ||
		    read_u64(size_path, &sectors_512) != 0 || sectors_512 == 0 ||
	    sectors_512 > UINT64_MAX / UINT64_C(512) ||
	    read_uevent_value(uevent, "DEVNAME=", devname, sizeof(devname)) != 0 ||
	    strcmp(devname, entry->d_name) != 0 ||
	    disk_has_userdata_partition(entry->d_name) != 1)
			continue;
		emit("BLOCK_DISK_SEEN name=%s sectors_512=%" PRIu64
		     " bytes=%" PRIu64, entry->d_name, sectors_512,
		     sectors_512 * UINT64_C(512));
		if (++matches > 1) {
			closedir(dir);
			return errno = EEXIST, -1;
		}
		strcpy(userdata_disk_name, entry->d_name);
	}
	closedir(dir);
	if (matches != 1)
		return errno = ENODEV, -1;
	if (sysfs_name_path(userdata_disk_uevent, sizeof(userdata_disk_uevent),
			    userdata_disk_name, "uevent") != 0 ||
	    sysfs_name_path(userdata_disk_dev, sizeof(userdata_disk_dev),
			    userdata_disk_name, "dev") != 0)
		return -1;
	{
		int n = snprintf(userdata_disk_path, sizeof(userdata_disk_path),
				 "/dev/%s", userdata_disk_name);
		if (n < 0 || (size_t)n >= sizeof(userdata_disk_path))
			return errno = ENAMETOOLONG, -1;
	}
	emit("USERDATA_DISK_MATCH name=%s unique_partname=userdata",
	     userdata_disk_name);
	return 0;
}

static int discover_userdata_partition(void)
{
	DIR *dir;
	struct dirent *entry;
	char uevent[PATH_MAX], part_name[128], devname[NAME_MAX + 1];
	char parent[NAME_MAX + 1];
	unsigned int matches = 0;
	if (!userdata_disk_name[0])
		return errno = EAGAIN, -1;
	dir = opendir(SYS_CLASS_BLOCK);
	if (!dir)
		return -1;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.')
			continue;
		if (sysfs_name_path(uevent, sizeof(uevent), entry->d_name,
				    "uevent") != 0 ||
		    !has_line(uevent, "DEVTYPE=partition") ||
		    parent_disk_name(entry->d_name, parent, sizeof(parent)) != 0 ||
		    strcmp(parent, userdata_disk_name) != 0 ||
		    !has_line(uevent, "PARTNAME=userdata"))
			continue;
		if (read_uevent_value(uevent, "DEVNAME=", devname,
				     sizeof(devname)) != 0 ||
		    strcmp(devname, entry->d_name) != 0 ||
		    read_uevent_value(uevent, "PARTNAME=", part_name,
				     sizeof(part_name)) != 0 ||
		    strcmp(part_name, "userdata") != 0)
			continue;
		emit("USERDATA_PARTITION_SEEN name=%s partname=%s",
		     entry->d_name, part_name);
		if (++matches > 1) {
			closedir(dir);
			return errno = EEXIST, -1;
		}
		strcpy(userdata_part_name, entry->d_name);
	}
	closedir(dir);
	if (matches != 1)
		return errno = ENOENT, -1;
	if (sysfs_name_path(userdata_part_uevent, sizeof(userdata_part_uevent),
			    userdata_part_name, "uevent") != 0 ||
	    sysfs_name_path(userdata_part_dev, sizeof(userdata_part_dev),
			    userdata_part_name, "dev") != 0)
		return -1;
	{
		int n = snprintf(userdata_part_path, sizeof(userdata_part_path),
				 "/dev/%s", userdata_part_name);
		if (n < 0 || (size_t)n >= sizeof(userdata_part_path))
			return errno = ENAMETOOLONG, -1;
	}
	emit("USERDATA_PARTITION_MATCH path=%s", userdata_part_path);
	return 0;
}

static int rescan_userdata_partition_table(void)
{
	struct stat disk_st;
	uint64_t bytes = 0, sectors_512 = 0, logical_sysfs = 0;
	unsigned int logical_block_size = 0;
	int fd, result, saved;
	char path[PATH_MAX];
	char physical[32] = "unknown";
	if (!userdata_disk_name[0])
		return errno = EAGAIN, -1;
	if (stat(userdata_disk_path, &disk_st) != 0)
		return -1;
	if (!S_ISBLK(disk_st.st_mode))
		return errno = ENODEV, -1;
	fd = open(userdata_disk_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (read_disk_geometry(fd, &bytes, &logical_block_size) != 0) {
		saved = errno;
		close(fd);
		return errno = saved, -1;
	}
	if (sysfs_name_path(path, sizeof(path), userdata_disk_name,
			    "queue/physical_block_size") == 0)
		(void)read_trimmed(path, physical, sizeof(physical));
	if (sysfs_name_path(path, sizeof(path), userdata_disk_name, "size") == 0)
		(void)read_u64(path, &sectors_512);
	if (sysfs_name_path(path, sizeof(path), userdata_disk_name,
			    "queue/logical_block_size") == 0)
		(void)read_u64(path, &logical_sysfs);
	emit("USERDATA_DISK_GEOMETRY name=%s bytes=%" PRIu64
	     " ioctl_logical=%u queue_logical=%" PRIu64
	     " queue_physical=%s sectors_512=%" PRIu64,
	     userdata_disk_name, bytes, logical_block_size, logical_sysfs,
	     physical, sectors_512);
	result = ioctl(fd, BLKRRPART, 0);
	saved = errno;
	close(fd);
	if (result == 0) {
		emit("USERDATA_BLKRRPART_PASS disk=%s", userdata_disk_path);
		return 0;
	}
	emit("USERDATA_BLKRRPART_FAIL disk=%s errno=%d",
	     userdata_disk_path, saved);
	errno = saved;
	return -1;
}

static int validate_userdata(void)
{
	char expected_devname[NAME_MAX + 16];
	char expected_disk_devname[NAME_MAX + 16];
	struct stat disk_st, part_st;
	unsigned int maj, min, logical_block_size;
	uint64_t disk_bytes, partition_bytes;
	int disk_fd = -1, part_fd = -1, result = -1, saved = 0;
	int n;
	n = snprintf(expected_disk_devname, sizeof(expected_disk_devname),
		     "DEVNAME=%s", userdata_disk_name);
	if (n < 0 || (size_t)n >= sizeof(expected_disk_devname) ||
	    !has_line(userdata_disk_uevent, "DEVTYPE=disk") ||
	    !has_line(userdata_disk_uevent, expected_disk_devname))
		return errno = ENODEV, -1;
	n = snprintf(expected_devname, sizeof(expected_devname),
		     "DEVNAME=%s", userdata_part_name);
	if (n < 0 || (size_t)n >= sizeof(expected_devname) ||
	    !has_line(userdata_part_uevent, expected_devname) ||
	    !has_line(userdata_part_uevent, "DEVTYPE=partition") ||
	    !has_line(userdata_part_uevent, "PARTNAME=userdata"))
		return errno = ENODEV, -1;
	if (stat(userdata_disk_path, &disk_st) != 0 || !S_ISBLK(disk_st.st_mode) ||
	    stat(userdata_part_path, &part_st) != 0 || !S_ISBLK(part_st.st_mode))
		return errno = ENODEV, -1;
	if (parse_dev(userdata_disk_dev, &maj, &min) != 0 ||
	    major(disk_st.st_rdev) != maj || minor(disk_st.st_rdev) != min ||
	    parse_dev(userdata_part_dev, &maj, &min) != 0 ||
	    major(part_st.st_rdev) != maj || minor(part_st.st_rdev) != min)
		return errno = ENODEV, -1;
	disk_fd = open(userdata_disk_path, O_RDONLY | O_CLOEXEC);
	if (disk_fd < 0)
		return -1;
	part_fd = open(userdata_part_path, O_RDONLY | O_CLOEXEC);
	if (part_fd < 0) {
		saved = errno;
		goto out;
	}
	if (read_disk_geometry(disk_fd, &disk_bytes, &logical_block_size) != 0 ||
	    read_partition_geometry(part_fd, disk_bytes, logical_block_size,
				    &partition_bytes) != 0) {
		saved = errno ? errno : EINVAL;
		goto out;
	}
	emit("USERDATA_GEOMETRY_PASS disk_bytes=%" PRIu64
	     " partition_bytes=%" PRIu64 " logical_sector_bytes=%u",
	     disk_bytes, partition_bytes, logical_block_size);
	result = 0;
out:
	if (part_fd >= 0)
		close(part_fd);
	if (disk_fd >= 0)
		close(disk_fd);
	if (result != 0)
		errno = saved;
	return result;
}

static int load_module(const char *path, const char *sysname)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	int saved;
	if (fd < 0)
		return -1;
	if (syscall(SYS_finit_module, fd, "", 0) == 0) {
		close(fd);
		emit("MODULE_LOAD_PASS path=%s", path);
		return 0;
	}
	saved = errno;
	close(fd);
	if (saved == EEXIST && access(sysname, F_OK) == 0) {
		emit("MODULE_ALREADY_PRESENT name=%s", sysname);
		return 0;
	}
	errno = saved;
	return -1;
}

static void load_dp_module_stack(void)
{
	static const struct { const char *path; const char *sysname; } modules[] = {
		{ "/lib/modules/dp/aux-hpd-bridge.ko", "/sys/module/aux_hpd_bridge" },
		{ "/lib/modules/dp/qmi_helpers.ko", "/sys/module/qmi_helpers" },
		{ "/lib/modules/dp/qcom_pdr_msg.ko", "/sys/module/qcom_pdr_msg" },
		{ "/lib/modules/dp/pdr_interface.ko", "/sys/module/pdr_interface" },
		{ "/lib/modules/dp/pmic_glink.ko", "/sys/module/pmic_glink" },
		{ "/lib/modules/dp/pmic_glink_altmode.ko", "/sys/module/pmic_glink_altmode" },
		{ "/lib/modules/dp/qcom_pil_info.ko", "/sys/module/qcom_pil_info" },
		{ "/lib/modules/dp/qcom_glink_smem.ko", "/sys/module/qcom_glink_smem" },
		{ "/lib/modules/dp/qcom_common.ko", "/sys/module/qcom_common" },
		{ "/lib/modules/dp/qcom_pd_mapper.ko", "/sys/module/qcom_pd_mapper" },
		{ "/lib/modules/dp/qcom_sysmon.ko", "/sys/module/qcom_sysmon" },
		{ "/lib/modules/dp/qcom_q6v5.ko", "/sys/module/qcom_q6v5" },
		{ "/lib/modules/dp/qcom_q6v5_pas.ko", "/sys/module/qcom_q6v5_pas" },
		{ "/lib/modules/dp/typec_ucsi.ko", "/sys/module/typec_ucsi" },
		{ "/lib/modules/dp/ucsi_glink.ko", "/sys/module/ucsi_glink" },
		{ "/lib/modules/dp/aux-bridge.ko", "/sys/module/aux_bridge" },
		{ "/lib/modules/dp/phy-qcom-qmp-combo.ko", "/sys/module/phy_qcom_qmp_combo" },
		{ "/lib/modules/dp/typec_displayport.ko", "/sys/module/typec_displayport" },
		{ "/lib/modules/dp/qcom_q6v5_adsp.ko", "/sys/module/qcom_q6v5_adsp" },
	};
	unsigned int i, passed = 0, failed = 0;
	for (i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
		if (load_module(modules[i].path, modules[i].sysname) == 0) {
			passed++;
		} else {
			int saved = errno;
			emit("DP_MODULE_LOAD_FAIL path=%s errno=%d", modules[i].path, saved);
			errno = saved;
			failed++;
		}
	}
	emit("DP_MODULE_STACK_DONE passed=%u failed=%u total=%u",
	     passed, failed, (unsigned int)(sizeof(modules) / sizeof(modules[0])));
}

static void load_battery_gauge(void)
{
	int saved;

	if (load_module("/lib/modules/power/max77775-battery-ro.ko",
			"/sys/module/max77775_battery_ro") == 0) {
		emit("BATTERY_GAUGE_MODULE_INSERTED");
		return;
	}
	saved = errno;
	emit("BATTERY_GAUGE_MODULE_INSERT_FAIL errno=%d", saved);
}

static void log_usb_tty_state(const char *stage)
{
	struct stat dev_st, sys_st, udc_st, module_st;
	int dev_result = stat("/dev/ttyGS0", &dev_st);
	int dev_error = dev_result == 0 ? 0 : errno;
	int sys_result = stat("/sys/class/tty/ttyGS0", &sys_st);
	int sys_error = sys_result == 0 ? 0 : errno;
	int udc_result = stat("/sys/class/udc", &udc_st);
	int udc_error = udc_result == 0 ? 0 : errno;
	int module_result = stat("/sys/module/g_serial", &module_st);
	int module_error = module_result == 0 ? 0 : errno;
	if (dev_result == 0) {
		emit("USB_TTYGS0_STATE stage=%s dev=present mode=%o major=%u minor=%u sysfs=%s udc=%s g_serial=%s",
		     stage, (unsigned int)(dev_st.st_mode & 07777),
		     (unsigned int)major(dev_st.st_rdev), (unsigned int)minor(dev_st.st_rdev),
		     sys_result == 0 ? "present" : "missing",
		     udc_result == 0 ? "present" : "missing",
		     module_result == 0 ? "present" : "missing");
	} else {
		emit("USB_TTYGS0_STATE stage=%s dev=missing errno=%d sysfs=%s sysfs_errno=%d udc=%s udc_errno=%d g_serial=%s g_serial_errno=%d",
		     stage, dev_error,
		     sys_result == 0 ? "present" : "missing", sys_error,
		     udc_result == 0 ? "present" : "missing", udc_error,
		     module_result == 0 ? "present" : "missing", module_error);
	}
}

static void wait_for_usb_ttygs0(unsigned int timeout_ms)
{
	struct timespec delay = { .tv_sec = 0, .tv_nsec = 250000000L };
	unsigned int elapsed;
	struct stat st;
	for (elapsed = 0; elapsed <= timeout_ms; elapsed += 250) {
		if (stat("/dev/ttyGS0", &st) == 0) {
			emit("USB_TTYGS0_WAIT_PASS elapsed_ms=%u", elapsed);
			return;
		}
		if (elapsed < timeout_ms)
			(void)nanosleep(&delay, NULL);
	}
	emit("USB_TTYGS0_WAIT_TIMEOUT elapsed_ms=%u errno=%d", timeout_ms, errno);
}

static int wait_for_userdata(void)
{
	unsigned int sec;
	bool rescan_attempted = false;
	struct timespec delay = { .tv_sec = 1, .tv_nsec = 0 };
	for (sec = 0; sec < 120; sec++) {
		struct stat st;
		int discover_error = 0;
		if (!userdata_disk_name[0] && discover_userdata_disk() != 0)
			discover_error = errno;
		if (userdata_disk_name[0]) {
			if (discover_userdata_partition() == 0 &&
			    stat(userdata_part_path, &st) == 0 && S_ISBLK(st.st_mode) &&
			    validate_userdata() == 0) {
				emit("USERDATA_IDENTITY_PASS path=%s partname=userdata",
				     userdata_part_path);
				return 0;
			}
            if (!rescan_attempted && sec >= 10) {
				int result = rescan_userdata_partition_table();
				int saved = errno;
				if (result == 0 || saved != EAGAIN)
					rescan_attempted = true;
				if (result != 0)
					emit("USERDATA_RESCAN_NOT_COMPLETED errno=%d", saved);
			}
		}
		if (sec % 10 == 0)
			emit("WAIT_USERDATA second=%u discover_errno=%d disk=%s part=%s errno=%d",
			     sec, discover_error,
			     userdata_disk_name[0] ? userdata_disk_name : "none",
			     userdata_part_name[0] ? userdata_part_name : "none", errno);
		while (nanosleep(&delay, &delay) != 0 && errno == EINTR)
			;
		delay.tv_sec = 1;
		delay.tv_nsec = 0;
	}
	return errno = ETIMEDOUT, -1;
}

static int check_no_fscrypt(int fd)
{
	struct fscrypt_get_policy_ex_arg arg;
	memset(&arg, 0, sizeof(arg));
	arg.policy_size = sizeof(arg.policy);
	if (ioctl(fd, FS_IOC_GET_ENCRYPTION_POLICY_EX, &arg) == 0)
		return errno = EACCES, -1;
	if (errno != ENODATA)
		return -1;
	return 0;
}

static int validate_image_file(int fd, const struct stat *path_st)
{
	static const unsigned char uuid[16] = EXPECTED_UUID_BYTES;
	unsigned char magic[2];
	unsigned char actual_uuid[16];
	struct stat st;
	struct statfs fs;
	ssize_t n;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
	    st.st_gid != 0 || (st.st_mode & 0777) != 0600 || st.st_nlink != 1 ||
	    st.st_dev != path_st->st_dev ||
	    st.st_ino != path_st->st_ino)
		return errno = EINVAL, -1;
	if (fstatfs(fd, &fs) != 0 || (long)fs.f_type != F2FS_SUPER_MAGIC)
		return errno = EINVAL, -1;
	if (check_no_fscrypt(fd) != 0)
		return -1;
	n = pread(fd, magic, sizeof(magic), 1024 + 0x38);
	if (n != (ssize_t)sizeof(magic) || magic[0] != 0x53 || magic[1] != 0xef)
		return errno = EINVAL, -1;
	n = pread(fd, actual_uuid, sizeof(actual_uuid), 1024 + 0x68);
	if (n != (ssize_t)sizeof(actual_uuid) ||
	    memcmp(actual_uuid, uuid, sizeof(uuid)) != 0)
		return errno = EINVAL, -1;
	return 0;
}

static int attach_loop(int image_fd, const struct stat *image_st,
		       int *loop_fd_out, char *loop_path, size_t path_size)
{
	struct loop_info64 info;
	struct stat st;
	int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
	int index;
	int loop_fd;
	if (ctl < 0)
		return -1;
	index = ioctl(ctl, LOOP_CTL_GET_FREE);
	close(ctl);
	if (index < 0)
		return -1;
	if (snprintf(loop_path, path_size, "/dev/loop%d", index) >=
	    (int)path_size)
		return errno = ENAMETOOLONG, -1;
	if (stat(loop_path, &st) != 0 || !S_ISBLK(st.st_mode) ||
	    major(st.st_rdev) != 7 || minor(st.st_rdev) != (unsigned int)index)
		return errno = ENODEV, -1;
	loop_fd = open(loop_path, O_RDWR | O_CLOEXEC);
	if (loop_fd < 0)
		return -1;
	if (ioctl(loop_fd, LOOP_SET_FD, image_fd) != 0) {
		int saved = errno;
		close(loop_fd);
		errno = saved;
		return -1;
	}
	memset(&info, 0, sizeof(info));
	info.lo_flags = LO_FLAGS_AUTOCLEAR;
	(void)snprintf((char *)info.lo_file_name, sizeof(info.lo_file_name),
		       "%s", "rootfs.ext4");
	if (ioctl(loop_fd, LOOP_SET_STATUS64, &info) != 0 ||
	    ioctl(loop_fd, LOOP_GET_STATUS64, &info) != 0 ||
	    info.lo_device != (uint64_t)image_st->st_dev ||
	    info.lo_inode != (uint64_t)image_st->st_ino || info.lo_offset != 0 ||
	    info.lo_sizelimit != 0 || !(info.lo_flags & LO_FLAGS_AUTOCLEAR)) {
		int saved = errno ? errno : EINVAL;
		(void)ioctl(loop_fd, LOOP_CLR_FD, 0);
		close(loop_fd);
		errno = saved;
		return -1;
	}
	*loop_fd_out = loop_fd;
	return 0;
}

static int verify_rootfs(void)
{
	char marker[sizeof(ROOTFS_MARKER) + 1];
	char target[128];
	ssize_t target_length;
	int fd;
	ssize_t n;
	struct statfs fs;
	struct statvfs vfs;
	if (statfs(ROOT_MOUNT, &fs) != 0 ||
	    (long)fs.f_type != EXT4_SUPER_MAGIC ||
	    statvfs(ROOT_MOUNT, &vfs) != 0 || (vfs.f_flag & ST_RDONLY))
		return errno = EROFS, -1;
	fd = open(ROOT_MOUNT "/etc/e3q-rootfs.id", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	n = read(fd, marker, sizeof(marker));
	close(fd);
	if (n != (ssize_t)(sizeof(ROOTFS_MARKER) - 1) ||
	    memcmp(marker, ROOTFS_MARKER, sizeof(ROOTFS_MARKER) - 1) != 0)
		return errno = EINVAL, -1;
	target_length = readlink(ROOT_MOUNT "/sbin/init", target,
				 sizeof(target) - 1);
	if (target_length <= 0 || (size_t)target_length >= sizeof(target) - 1)
		return errno = ENOEXEC, -1;
	target[target_length] = '\0';
	if (strcmp(target, "../lib/systemd/systemd") != 0 ||
	    access(ROOT_MOUNT "/usr/lib/systemd/systemd", X_OK) != 0 ||
	    access(ROOT_MOUNT "/usr/bin/bash", X_OK) != 0 ||
	    access(ROOT_MOUNT "/lib/ld-linux-aarch64.so.1", X_OK) != 0)
		return errno = ENOEXEC, -1;
	return 0;
}

/* Validate the root that PID 1 will actually execute in after MS_MOVE.
 * The pre-switch verifier checks the image through ROOT_MOUNT; this second
 * check catches a successful chroot into the wrong mount/tree before a shell
 * or systemd is started. */
static int verify_switched_root(void)
{
	struct statfs rootfs, runfs;
	char target[128];
	ssize_t target_length;
	if (statfs("/", &rootfs) != 0 ||
	    (long)rootfs.f_type != EXT4_SUPER_MAGIC ||
	    statfs("/run", &runfs) != 0 ||
	    (long)runfs.f_type != TMPFS_MAGIC)
		return errno = EINVAL, -1;
	if (mountinfo_type_at("/proc/self/mountinfo", "/run", "tmpfs") != 1 ||
	    mountinfo_type_at("/proc/self/mountinfo", "/dev", "devtmpfs") != 1)
		return errno = EINVAL, -1;
	target_length = readlink("/sbin/init", target, sizeof(target) - 1);
	if (target_length <= 0 || (size_t)target_length >= sizeof(target) - 1)
		return errno = ENOEXEC, -1;
	target[target_length] = '\0';
	if (strcmp(target, "../lib/systemd/systemd") != 0 ||
	    access("/usr/lib/systemd/systemd", X_OK) != 0 ||
	    access("/usr/bin/bash", X_OK) != 0 ||
	    access("/lib/ld-linux-aarch64.so.1", X_OK) != 0)
		return errno = ENOEXEC, -1;
	return 0;
}

static void ram_fallback(const char *stage)
{
	unsigned int attempt = 0;
	long result;
	int saved;
	emit("RAM_FALLBACK stage=%s errno=%d", stage, errno);
	if (userdata_mount_active) {
		emit("RAM_FALLBACK_SYNC_BEGIN stage=%s", stage);
		sync();
		emit("RAM_FALLBACK_SYNC_END stage=%s", stage);
	}
	for (;;) {
		attempt++;
		emit("AUTO_DOWNLOAD_REQUEST stage=%s attempt=%u", stage, attempt);
		result = syscall(SYS_reboot, LINUX_REBOOT_MAGIC1,
				 LINUX_REBOOT_MAGIC2,
				 LINUX_REBOOT_CMD_RESTART2, "download");
		saved = result < 0 ? errno : 0;
		emit("AUTO_DOWNLOAD_RETURN stage=%s attempt=%u result=%ld errno=%d",
		     stage, attempt, result, saved);
		/* Keep retrying the Download-mode request if the reboot syscall returns. */
		sleep(5);
	}
}

static int e3q_move_mount(const char *from, const char *to)
{
	if (mount(from, to, NULL, MS_MOVE, NULL) != 0)
		return -1;
	return 0;
}

static int expose_kernel_modules_to_rootfs(void)
{
	struct stat st;
	struct statvfs vfs;
	const char *source = "/lib/modules/" RELEASE;
	const char *parent = ROOT_MOUNT "/lib/modules";
	const char *target = ROOT_MOUNT "/lib/modules/" RELEASE;

	if (stat(source, &st) != 0)
		return -1;
	if (!S_ISDIR(st.st_mode))
		return errno = ENOTDIR, -1;
	if (ensure_dir(ROOT_MOUNT "/lib", 0755) != 0 ||
	    ensure_dir(parent, 0755) != 0 ||
	    ensure_dir(target, 0755) != 0)
		return -1;
	if (mount(source, target, NULL, MS_BIND, NULL) != 0)
		return -1;
	if (mount(NULL, target, NULL,
		  MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV,
		  NULL) != 0) {
		int saved = errno;
		(void)umount2(target, MNT_DETACH);
		errno = saved;
		return -1;
	}
	if (statvfs(target, &vfs) != 0) {
		int saved = errno;
		(void)umount2(target, MNT_DETACH);
		errno = saved;
		return -1;
	}
	if ((vfs.f_flag & ST_RDONLY) == 0) {
		(void)umount2(target, MNT_DETACH);
		errno = EROFS;
		return -1;
	}
	emit("ROOTFS_KERNEL_MODULES_BIND_PASS release=%s readonly=1",
	     RELEASE);
	return 0;
}

int main(void)
{
	static const struct { const char *path; const char *name; } modules[] = {
		{ "/lib/modules/phy-qcom-qmp-ufs.ko", "/sys/module/phy_qcom_qmp_ufs" },
		{ "/lib/modules/ufs-qcom.ko", "/sys/module/ufs_qcom" },
		{ "/lib/modules/f2fs.ko", "/sys/module/f2fs" },
	};
	struct stat image_path_st;
	struct statvfs data_vfs;
	int image_fd = -1;
	int loop_fd = -1;
	char loop_path[64];
	size_t i;

	if (getpid() != 1)
		for (;;)
			pause();
	(void)prctl(PR_SET_NAME, "e3q-arch-pid1-r3g", 0, 0, 0);
	(void)ensure_dir("/proc", 0555);
	(void)ensure_dir("/sys", 0555);
	(void)ensure_dir("/dev", 0755);
	if (ensure_fs("proc", "/proc", "proc", PROC_SUPER_MAGIC,
		      MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) != 0)
		ram_fallback("mount-proc");
	if (ensure_devtmpfs() != 0)
		ram_fallback("mount-devtmpfs");
	emit("DEVTMPFS_MOUNT_PASS mountinfo=/proc/self/mountinfo");
	redirect_console();
	if (ensure_fs("sysfs", "/sys", "sysfs", SYSFS_MAGIC,
		      MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) != 0)
		ram_fallback("mount-sysfs");
	emit("ENTER pid=1 release=%s", RELEASE);
	for (i = 0; i < sizeof(modules) / sizeof(modules[0]); i++) {
		if (load_module(modules[i].path, modules[i].name) != 0)
			ram_fallback("exact-r26-module-load");
	}
	if (wait_for_userdata() != 0)
		ram_fallback("exact-userdata-wait");
	if (ensure_dir(DATA_MOUNT, 0755) != 0 || ensure_dir(ROOT_MOUNT, 0755) != 0)
		ram_fallback("create-mountpoints");
	if (mount(userdata_part_path, DATA_MOUNT, "f2fs",
		  MS_NOSUID | MS_NODEV | MS_NOATIME, NULL) != 0)
		ram_fallback("mount-userdata-rw-f2fs");
	userdata_mount_active = true;
	if (mount_type(DATA_MOUNT, F2FS_SUPER_MAGIC) != 1 ||
	    statvfs(DATA_MOUNT, &data_vfs) != 0 || (data_vfs.f_flag & ST_RDONLY))
		ram_fallback("verify-userdata-rw-f2fs");
	if (ensure_dir(DATA_MOUNT "/e3q-m4-5-linux-root", 0700) != 0 ||
	    ensure_dir(STAGE_DIR, 0700) != 0)
		ram_fallback("rootfs-parent");
	if (open_stage_log() != 0)
		emit("STAGE_LOG_OPEN_FAIL path=%s errno=%d", STAGE_LOG_PATH, errno);
	else {
		emit("STAGE_LOG_OPEN_PASS path=%s", STAGE_LOG_PATH);
		record_display_diagnostics();
	}
	if (stat(IMAGE_PATH, &image_path_st) != 0 || !S_ISREG(image_path_st.st_mode))
		ram_fallback("rootfs-file-stat");
	image_fd = open(IMAGE_PATH, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (image_fd < 0 || validate_image_file(image_fd, &image_path_st) != 0)
		ram_fallback("rootfs-file-contract");
	if (attach_loop(image_fd, &image_path_st, &loop_fd, loop_path,
			 sizeof(loop_path)) != 0)
		ram_fallback("loop-attach-and-identity");
	if (mount(loop_path, ROOT_MOUNT, "ext4", MS_NOATIME, "commit=30") != 0)
		ram_fallback("mount-rootfs-rw-ext4");
	if (verify_rootfs() != 0)
		ram_fallback("verify-rootfs-identity-and-init");
	emit("ROOTFS_MOUNT_PASS loop=%s bytes=%" PRIu64 " identity=uuid-marker-validated rw=1",
	     loop_path, (uint64_t)image_path_st.st_size);
	load_dp_module_stack();
	load_battery_gauge();
	if (expose_kernel_modules_to_rootfs() != 0) {
		emit("ROOTFS_KERNEL_MODULES_BIND_FAIL release=%s errno=%d",
		     RELEASE, errno);
		ram_fallback("bind-kernel-release-modules-readonly");
	}
	if (ensure_dir(ROOT_MOUNT "/mnt/e3q-android-data", 0755) != 0 ||
	    ensure_dir(ROOT_MOUNT "/run", 0755) != 0 ||
	    ensure_dir(ROOT_MOUNT "/tmp", 01777) != 0)
		ram_fallback("rootfs-runtime-mountpoints");
	if (mount("tmpfs", ROOT_MOUNT "/run", "tmpfs",
		  MS_NOSUID | MS_NODEV, "mode=0755,size=201326592") != 0 ||
	    mount("tmpfs", ROOT_MOUNT "/tmp", "tmpfs",
		  MS_NOSUID | MS_NODEV, "mode=1777,size=268435456") != 0)
		ram_fallback("mount-run-tmpfs");
	if (e3q_move_mount(DATA_MOUNT, ROOT_MOUNT "/mnt/e3q-android-data") != 0)
		ram_fallback("move-userdata-into-root");
	if (e3q_move_mount("/dev", ROOT_MOUNT "/dev") != 0 ||
	    e3q_move_mount("/proc", ROOT_MOUNT "/proc") != 0 ||
	    e3q_move_mount("/sys", ROOT_MOUNT "/sys") != 0)
		ram_fallback("move-pseudo-filesystems");
	/* Keep cwd anchored inside the new root mount across MS_MOVE. Changing to
	 * "/" after moving it can still resolve against the initramfs root; the
	 * old sequence then chrooted into initramfs and got ENOENT for /run and
	 * /sbin/init despite the mounted Arch image being valid. */
	if (chdir(ROOT_MOUNT) != 0)
		ram_fallback("switch-root-cwd-newroot");
	emit("SWITCH_ROOT_CWD_READY path=%s", ROOT_MOUNT);
	if (mount(ROOT_MOUNT, "/", NULL, MS_MOVE, NULL) != 0)
		ram_fallback("switch-root-move");
	if (chroot(".") != 0 || chdir("/") != 0)
		ram_fallback("switch-root-chroot");
	if (verify_switched_root() != 0)
		ram_fallback("switch-root-identity-and-runtime-contract");
	emit("SWITCH_ROOT_VALIDATE_PASS rootfs=ext4 run=tmpfs dev=devtmpfs init=systemd bash=present");
	redirect_console();
	wait_for_usb_ttygs0(5000);
	log_usb_tty_state("pre-systemd-getty");
	emit("USB_CDC_GETTY_HANDOFF unit=serial-getty@ttyGS0.service");
	emit("SYSTEMD_EXEC_BEGIN root=/ image=%s", IMAGE_PATH);
	{
		char *const init_argv[] = { (char *)"/sbin/init", NULL };
		execv("/sbin/init", init_argv);
	}
	emit("SYSTEMD_EXEC_FAILED errno=%d; requesting Download reboot", errno);
	(void)sync();
	(void)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
		      LINUX_REBOOT_CMD_RESTART2, "download");
	for (;;)
		pause();
	return 127;
}
