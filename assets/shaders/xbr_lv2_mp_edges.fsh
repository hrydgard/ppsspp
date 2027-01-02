/*
   Hyllian's xBR-lv2 Shader Accuracy (tweak by guest.r), multi-pass version
   Pass 2 of 3: edge rules, at 1x

   Copyright (C) 2011-2015 Hyllian - sergiogdb@gmail.com

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software and associated documentation files (the "Software"), to deal
   in the Software without restriction, including without limitation the rights
   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
   copies of the Software, and to permit persons to whom the Software is
   furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
   THE SOFTWARE.

   Incorporates some of the ideas from SABR shader. Thanks to Joshua Street.
*/

// One channel per corner of the pixel (r = bottom right, g = top right, b = top left,
// a = bottom left), each with these flags added up, / 255:
//  1 = weak 45 degree edge, 2 = 45 degree edge, 4 = 30 degree edge, 8 = 60 degree edge,
// 16 = blend with the next neighbor counterclockwise (F for the bottom right corner), not the other.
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

const float lv2_cf      = 2.0;
const vec3 rgbw         = vec3(14.352, 28.176, 5.472);
const vec4 eq_threshold = vec4(15.0, 15.0, 15.0, 15.0);

vec4 P(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta);
}

float luma(float x, float y) {
	return dot(P(x, y).rgb, rgbw);
}

float wd(vec4 a, vec4 b) {
	return dot(abs(a.rgb - b.rgb), rgbw);
}

vec4 diff(vec4 a, vec4 b) {
	return vec4(notEqual(a, b));
}

vec4 eq(vec4 a, vec4 b) {
	return step(abs(a - b), eq_threshold);
}

vec4 neq(vec4 a, vec4 b) {
	return vec4(1.0, 1.0, 1.0, 1.0) - eq(a, b);
}

void main() {
	//    A1 B1 C1
	// A0 A  B  C  C4
	// D0 D  E  F  F4
	// G0 G  H  I  I4
	//    G5 H5 I5
	vec4 A = P(-1.0, -1.0);
	vec4 B = P( 0.0, -1.0);
	vec4 C = P( 1.0, -1.0);
	vec4 D = P(-1.0,  0.0);
	vec4 E = P( 0.0,  0.0);
	vec4 F = P( 1.0,  0.0);
	vec4 G = P(-1.0,  1.0);
	vec4 H = P( 0.0,  1.0);
	vec4 I = P( 1.0,  1.0);

	vec4 b = vec4(dot(B.rgb, rgbw), dot(D.rgb, rgbw), dot(H.rgb, rgbw), dot(F.rgb, rgbw));
	vec4 e = vec4(dot(E.rgb, rgbw));
	vec4 f = b.wxyz;
	vec4 h = b.zwxy;

	vec4 irlv0 = diff(e, f) * diff(e, h);

	// Seen from E, H-F is the edge direction at its bottom right corner and the top left one (which
	// belongs to A). At the other two (which belong to B and D) it's the other diagonal.
	vec4 state = floor(vec4(E.a, B.a, A.a, D.a) * 4.0 + 0.5);
	state.yw = vec2(4.0, 4.0) - state.yw;

	vec4 edri = step(state, vec4(2.5, 2.5, 2.5, 2.5)) * irlv0;
	if (edri.x + edri.y + edri.z + edri.w == 0.0) {
		gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
		return;
	}

	vec4 c  = vec4(dot(C.rgb, rgbw), dot(A.rgb, rgbw), dot(G.rgb, rgbw), dot(I.rgb, rgbw));
	vec4 d  = b.yzwx;
	vec4 g  = c.zwxy;
	vec4 i  = c.wxyz;
	vec4 i4 = vec4(luma( 2.0, 1.0), luma( 1.0, -2.0), luma(-2.0, -1.0), luma(-1.0,  2.0));
	vec4 i5 = vec4(luma( 1.0, 2.0), luma( 2.0, -1.0), luma(-1.0, -2.0), luma(-2.0,  1.0));
	vec4 h5 = vec4(luma( 0.0, 2.0), luma( 2.0,  0.0), luma( 0.0, -2.0), luma(-2.0,  0.0));
	vec4 f4 = h5.yzwx;

	// Corner rounding variant C of the single pass shader.
	vec4 irlv1 = irlv0 * (neq(f, b) * neq(f, c) + neq(h, d) * neq(h, g) + eq(e, i) * (neq(f, f4) * neq(f, i4) + neq(h, h5) * neq(h, i5)) + eq(e, g) + eq(e, c));
	vec4 irlv2l = diff(e, g) * diff(d, g);
	vec4 irlv2u = diff(e, c) * diff(b, c);

	vec4 edr = step(state, vec4(0.5, 0.5, 0.5, 0.5)) * step(vec4(0.5, 0.5, 0.5, 0.5), irlv1);

	vec4 fg = vec4(wd(F, G), wd(B, I), wd(D, C), wd(H, A));
	vec4 hc = vec4(wd(H, C), wd(F, A), wd(B, G), wd(D, I));
	vec4 edr_l = step(lv2_cf * fg, hc) * irlv2l * edr;
	vec4 edr_u = step(lv2_cf * hc, fg) * irlv2u * edr;

	vec4 ef = vec4(wd(E, F), wd(E, B), wd(E, D), wd(E, H));
	vec4 px = step(ef, ef.wxyz);

	gl_FragColor = (edri * (1.0 + 16.0 * px) + 2.0 * edr + 4.0 * edr_l + 8.0 * edr_u) / 255.0;
}
