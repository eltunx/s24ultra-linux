#!/bin/sh
mods=/lib/modules/e3q-bt
log() {
    if [ -w /dev/kmsg ]; then
        printf '<6>%s\n' "$*" > /dev/kmsg
    else
        echo "$*"
    fi
}
load_bt_module() {
    name=$1
    output=$(/sbin/insmod "$mods/$name.ko" 2>&1)
    rc=$?
    if [ "$rc" -eq 0 ]; then
        log "E3Q_BT_INITRD_MODULE_OK name=$name"
    else
        log "E3Q_BT_INITRD_MODULE_FAIL name=$name error=$output"
    fi
}
load_bt_module kpp
load_bt_module ecc
load_bt_module ecdh_generic
load_bt_module rfkill
load_bt_module bluetooth
load_bt_module btbcm
load_bt_module btqca
load_bt_module hci_uart
touch_mods=/lib/modules/e3q-touch
load_touch_module() {
    name=$1
    output=$(/sbin/insmod "$touch_mods/$name.ko" 2>&1)
    rc=$?
    if [ "$rc" -eq 0 ]; then
        log "E3Q_TOUCH_INITRD_MODULE_OK name=$name"
    else
        log "E3Q_TOUCH_INITRD_MODULE_FAIL name=$name error=$output"
    fi
}
load_touch_module spi-geni-qcom
load_touch_module e3q_s3916_report_input
exec /sbin/e3q-init "$@"
