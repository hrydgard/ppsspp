// xBRZ, multi-pass version for any output size. Pass 1 of 3: corner directions, at 1x.
// Based on the 4xBRZ shader (tex_4xbrz.csh) - Copyright (C) 2014-2016 DeSmuME team (GPL2+)
// Hyllians xBR-vertex code and texel mapping
// Copyright (C) 2011/2016 Hyllian - sergiogdb@gmail.com
// xBRZ itself is by Zenju.

// rgb: the input color.
// a:   the gradient at the corner shared by E, F, H and I, as state / 4:
//      0 = none, 1 = blend E and I, 2 = same but dominant, 3 = blend F and H, 4 = same but dominant.
// All four pixels around a corner need this comparison, so doing it per corner does it once.

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump int;
#endif

uniform sampler2D sampler0;
uniform vec2 u_texelDelta;
varying vec2 v_texcoord0;

#define DOMINANT_DIRECTION_THRESHOLD 3.6

vec3 P(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta).rgb;
}

float dist(vec3 a, vec3 b) {
	// https://en.wikipedia.org/wiki/YCbCr#ITU-R_BT.2020_conversion
	vec3 d = a - b;
	float y = dot(d, vec3(0.2627, 0.6780, 0.0593));
	float cb = (d.b - y) * (0.5 / (1.0 - 0.0593));
	float cr = (d.r - y) * (0.5 / (1.0 - 0.2627));
	return sqrt(y * y + cb * cb + cr * cr);
}

void main() {
	//    B  C
	// D  E  F  F4
	// G  H  I  I4
	//    H5 I5
	vec3 E = P(0.0, 0.0);
	vec3 F = P(1.0, 0.0);
	vec3 H = P(0.0, 1.0);
	vec3 I = P(1.0, 1.0);

	float state = 0.0;
	if (!((E == F && H == I) || (E == H && F == I))) {
		float hf = dist(P(-1.0, 1.0), E) + dist(E, P(1.0, -1.0)) + dist(P(0.0, 2.0), I) + dist(I, P(2.0, 0.0)) + 4.0 * dist(H, F);
		float ei = dist(P(-1.0, 0.0), H) + dist(H, P(1.0, 2.0)) + dist(P(0.0, -1.0), F) + dist(F, P(2.0, 1.0)) + 4.0 * dist(E, I);
		if (hf < ei) {
			state = DOMINANT_DIRECTION_THRESHOLD * hf < ei ? 2.0 : 1.0;
		} else if (ei < hf) {
			state = DOMINANT_DIRECTION_THRESHOLD * ei < hf ? 4.0 : 3.0;
		}
	}
	gl_FragColor = vec4(E, state / 4.0);
}
