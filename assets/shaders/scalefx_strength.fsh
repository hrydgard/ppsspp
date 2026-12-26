/*
   ScaleFX by Sp00kyFox, 2017-03-01, ported to PPSSPP
   Pass 2 of 5: strength of the interpolation candidates, at 1x

   ScaleFX is an edge interpolation algorithm specialized in pixel art. It
   interpolates edges up to level 6 and makes smooth transitions between
   different slopes, using only colors present in the original.

   Copyright (c) 2016 Sp00kyFox - ScaleFX@web.de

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
*/

// The output is stored as a square root. Strengths are mostly small, and would lose too much in 8 bits.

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
uniform vec4 u_setting;  // x: threshold, y: filter antialiased edges too
varying vec2 v_texcoord0;

vec4 M(float x, float y) {
	return texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta);
}

// corner strength
float str(float d, vec2 a, vec2 b) {
	float diff = a.x - a.y;
	float wght1 = max(u_setting.x - d, 0.0) / u_setting.x;
	float wght2 = clamp((1.0 - d) + (min(a.x, b.x) + a.x > min(a.y, b.y) + a.y ? diff : -diff), 0.0, 1.0);
	return (u_setting.y > 0.5 || 2.0 * d < a.x + a.y) ? (wght1 * wght2) * (a.x * a.y) : 0.0;
}

void main() {
	// grid   metric  pattern
	// A B    x y z   x y
	// D E F    o w   w z
	// G H I
	vec4 A = M(-1.0, -1.0);
	vec4 B = M( 0.0, -1.0);
	vec4 D = M(-1.0,  0.0);
	vec4 E = M( 0.0,  0.0);
	vec4 F = M( 1.0,  0.0);
	vec4 G = M(-1.0,  1.0);
	vec4 H = M( 0.0,  1.0);
	vec4 I = M( 1.0,  1.0);

	gl_FragColor = sqrt(vec4(
		str(D.z, vec2(D.w, E.y), vec2(A.w, D.y)),
		str(F.x, vec2(E.w, E.y), vec2(B.w, F.y)),
		str(H.z, vec2(E.w, H.y), vec2(H.w, I.y)),
		str(H.x, vec2(D.w, H.y), vec2(G.w, G.y))));
}
