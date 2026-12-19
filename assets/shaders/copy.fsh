// Plain copy, for chains where a later pass needs the input of the first one (see Sampler1).
#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump int;
#endif

uniform sampler2D sampler0;
varying vec2 v_texcoord0;

void main() {
	gl_FragColor = vec4(texture2D(sampler0, v_texcoord0).rgb, 1.0);
}
