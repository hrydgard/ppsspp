// xBRZ, multi-pass version for any output size. Pass 2 of 3: what to draw in each corner, at 1x.
// Based on the 4xBRZ shader (tex_4xbrz.csh) - Copyright (C) 2014-2016 DeSmuME team (GPL2+)
// Hyllians xBR-vertex code and texel mapping
// Copyright (C) 2011/2016 Hyllian - sergiogdb@gmail.com
// xBRZ itself is by Zenju.

// One channel per corner of the pixel (r = top left, g = top right, b = bottom right,
// a = bottom left), each with these flags added up, / 255:
//  1 = blend, 2 = blend along a line (otherwise only round the corner), 4 = the line is shallow,
//  8 = the line is steep, 16 = blend with the first neighbor (see corner()), not the second.
// All zero means the pixel is left alone.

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

#define EQUAL_COLOR_TOLERANCE (30.0 / 255.0)
#define STEEP_DIRECTION_THRESHOLD 2.2

vec4 P(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta);
}

float dist(vec3 a, vec3 b) {
	// https://en.wikipedia.org/wiki/YCbCr#ITU-R_BT.2020_conversion
	vec3 d = a - b;
	float y = dot(d, vec3(0.2627, 0.6780, 0.0593));
	float cb = (d.b - y) * (0.5 / (1.0 - 0.0593));
	float cr = (d.r - y) * (0.5 / (1.0 - 0.2627));
	return sqrt(y * y + cb * cb + cr * cr);
}

bool similar(vec3 a, vec3 b) {
	return dist(a, b) < EQUAL_COLOR_TOLERANCE;
}

// Written for the bottom right corner, the others pass their neighbors rotated. blend is 1, or 2 if
// dominant. blendC and blendG are the blends at E's corners next to C and G.
float corner(float blend, float blendC, float blendG, vec3 E, vec3 B, vec3 C, vec3 D, vec3 F, vec3 G, vec3 H, vec3 I) {
	if (blend == 0.0) {
		return 0.0;
	}
	float flags = 1.0;
	if (dist(E, F) <= dist(E, H)) {
		flags += 16.0;
	}
	bool line = blend > 1.5 || !(
		(blendC != 0.0 && !similar(E, G)) ||
		(blendG != 0.0 && !similar(E, C)) ||
		(!similar(E, I) && similar(G, H) && similar(H, I) && similar(I, F) && similar(F, C)));
	if (line) {
		flags += 2.0;
		float fg = dist(F, G);
		float hc = dist(H, C);
		if (STEEP_DIRECTION_THRESHOLD * fg <= hc && E != G && D != G) {
			flags += 4.0;
		}
		if (STEEP_DIRECTION_THRESHOLD * hc <= fg && E != C && B != C) {
			flags += 8.0;
		}
	}
	return flags;
}

void main() {
	// A B C
	// D E F
	// G H I
	vec4 A = P(-1.0, -1.0);
	vec4 B = P( 0.0, -1.0);
	vec4 D = P(-1.0,  0.0);
	vec4 E = P( 0.0,  0.0);
	vec3 F = P( 1.0,  0.0).rgb;
	vec3 H = P( 0.0,  1.0).rgb;

	// The top left corner belongs to A, the top right to B, the bottom right to E and the bottom left
	// to D. In the ones of B and D, E is on the F-H diagonal.
	vec4 blend = floor(vec4(A.a, B.a, E.a, D.a) * 4.0 + 0.5);
	blend.x = blend.x > 2.5 ? 0.0 : blend.x;
	blend.y = max(blend.y - 2.0, 0.0);
	blend.z = blend.z > 2.5 ? 0.0 : blend.z;
	blend.w = max(blend.w - 2.0, 0.0);

	bool b = E.rgb != B.rgb;
	bool d = E.rgb != D.rgb;
	bool f = E.rgb != F;
	bool h = E.rgb != H;
	blend.x = b && d ? blend.x : 0.0;
	blend.y = b && f ? blend.y : 0.0;
	blend.z = h && f ? blend.z : 0.0;
	blend.w = h && d ? blend.w : 0.0;

	if (blend.x + blend.y + blend.z + blend.w == 0.0) {
		gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
		return;
	}

	vec3 C = P( 1.0, -1.0).rgb;
	vec3 G = P(-1.0,  1.0).rgb;
	vec3 I = P( 1.0,  1.0).rgb;

	gl_FragColor = vec4(
		corner(blend.x, blend.w, blend.y, E.rgb, H, G, F, D.rgb, C, B.rgb, A.rgb),
		corner(blend.y, blend.x, blend.z, E.rgb, D.rgb, A.rgb, H, B.rgb, I, F, C),
		corner(blend.z, blend.y, blend.w, E.rgb, B.rgb, C, D.rgb, F, G, H, I),
		corner(blend.w, blend.z, blend.x, E.rgb, F, I, B.rgb, H, A.rgb, D.rgb, G)) / 255.0;
}
