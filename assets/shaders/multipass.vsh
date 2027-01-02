// Plain vertex shader for multi-pass shaders. There is no precision statement, so that the
// coordinates stay highp. Passes that address single texels need more than the 10 bits of mediump.
attribute vec4 a_position;
attribute vec2 a_texcoord0;
varying vec2 v_texcoord0;

void main() {
	v_texcoord0 = a_texcoord0;
	gl_Position = a_position;
}
