#ifndef E3Q_GPU_COPY_SHADERS_H
#define E3Q_GPU_COPY_SHADERS_H

/* Keep the exact runtime shaders visible to the host EGL regression. */
static const char E3Q_VERTEX_SHADER[] =
	"attribute vec2 a_pos;\n"
	"varying highp vec2 v_uv;\n"
	"void main() { v_uv = a_pos * 0.5 + 0.5; gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

static const char E3Q_FRAGMENT_SHADER[] =
	"precision highp float;\n"
	"uniform sampler2D u_source;\n"
	"uniform float u_width;\n"
	"uniform float u_overlay;\n"
	"varying highp vec2 v_uv;\n"
	"void main() {\n"
	"  float sx = floor(v_uv.x * u_width);\n"
	"  if (v_uv.x < 0.0 || v_uv.x >= 1.0 || v_uv.y < 0.0 || v_uv.y >= 1.0) discard;\n"
	"  if (u_overlay > 0.5 && mod(floor(sx / 64.0), 2.0) > 0.5) discard;\n"
	"  vec4 c = texture2D(u_source, v_uv);\n"
	"  gl_FragColor = vec4(c.rgb, 1.0);\n"
	"}\n";

#endif
