/*
   ScaleFX by Sp00kyFox, 2017-03-01, ported to PPSSPP
   Pass 3 of 5: resolves ambiguous corners at pixel junctions, at 1x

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

// sampler0: the strengths from pass 2.
// sampler1: the distances from pass 1.

#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
precision mediump int;
#endif

uniform sampler2D sampler0;
uniform sampler2D sampler1;
uniform vec2 u_texelDelta;
varying vec2 v_texcoord0;

const vec4 zero = vec4(0.0, 0.0, 0.0, 0.0);
const vec4 one  = vec4(1.0, 1.0, 1.0, 1.0);

vec4 S(float x, float y) {
	vec4 s = texture2D(sampler0, v_texcoord0 + vec2(x, y) * u_texelDelta);
	return s * s;
}

vec4 M(float x, float y) {
	return texture2D(sampler1, v_texcoord0 + vec2(x, y) * u_texelDelta);
}

// 1 where x < y, x > y, x <= y
vec4 LT(vec4 x, vec4 y) { return one - step(y, x); }
vec4 GT(vec4 x, vec4 y) { return one - step(x, y); }
vec4 LEQ(vec4 x, vec4 y) { return step(x, y); }
float GT1(float x, float y) { return 1.0 - step(x, y); }

// corner dominance at junctions
vec4 dom(vec3 x, vec3 y, vec3 z, vec3 w) {
	return 2.0 * vec4(x.y, y.y, z.y, w.y) - (vec4(x.x, y.x, z.x, w.x) + vec4(x.z, y.z, z.z, w.z));
}

// majority vote for ambiguous dominance junctions
vec4 vote(vec4 d) {
	return min(GT(d, zero) * (LEQ(d.yzwx, zero) * LEQ(d.wxyz, zero) + GT(d + d.zwxy, d.yzwx + d.wxyz)), one);
}

// necessary but not sufficient junction condition for orthogonal edges
float clr(vec2 crn, vec2 a, vec2 b) {
	return (crn.x >= max(min(a.x, a.y), min(b.x, b.y))) && (crn.y >= max(min(a.x, b.y), min(b.x, a.y))) ? 1.0 : 0.0;
}

// Inject strength without creating new contradictions. The corner in question is x.
float inject(vec4 j, vec4 s) {
	return min(j.x + (1.0 - j.y) * (1.0 - j.w) * GT1(s.x, 0.0) * (j.z + GT1(s.x + s.z, s.y + s.w)), 1.0);
}

void main() {
	// grid   metric  pattern
	// A B C  x y z   x y
	// D E F    o w   w z
	// G H I

	// metric data
	vec4 A = M(-1.0, -1.0);
	vec4 B = M( 0.0, -1.0);
	vec4 D = M(-1.0,  0.0);
	vec4 E = M( 0.0,  0.0);
	vec4 F = M( 1.0,  0.0);
	vec4 G = M(-1.0,  1.0);
	vec4 H = M( 0.0,  1.0);
	vec4 I = M( 1.0,  1.0);

	// strength data
	vec4 As = S(-1.0, -1.0);
	vec4 Bs = S( 0.0, -1.0);
	vec4 Cs = S( 1.0, -1.0);
	vec4 Ds = S(-1.0,  0.0);
	vec4 Es = S( 0.0,  0.0);
	vec4 Fs = S( 1.0,  0.0);
	vec4 Gs = S(-1.0,  1.0);
	vec4 Hs = S( 0.0,  1.0);
	vec4 Is = S( 1.0,  1.0);

	// strength and dominance at the four junctions
	vec4 jSx = vec4(As.z, Bs.w, Es.x, Ds.y);
	vec4 jSy = vec4(Bs.z, Cs.w, Fs.x, Es.y);
	vec4 jSz = vec4(Es.z, Fs.w, Is.x, Hs.y);
	vec4 jSw = vec4(Ds.z, Es.w, Hs.x, Gs.y);
	vec4 jx = vote(dom(As.yzw, Bs.zwx, Es.wxy, Ds.xyz));
	vec4 jy = vote(dom(Bs.yzw, Cs.zwx, Fs.wxy, Es.xyz));
	vec4 jz = vote(dom(Es.yzw, Fs.zwx, Is.wxy, Hs.xyz));
	vec4 jw = vote(dom(Ds.yzw, Es.zwx, Hs.wxy, Gs.xyz));

	vec4 res = vec4(
		inject(jx.zwxy, jSx.zwxy),
		inject(jy.wxyz, jSy.wxyz),
		inject(jz, jSz),
		inject(jw.yzwx, jSw.yzwx));

	// single pixel and end of line detection
	res = min(res * (vec4(jx.z, jy.w, jz.x, jw.y) + (one - res.wxyz * res.yzwx)), one);

	vec4 cleared = vec4(
		clr(vec2(D.z, E.x), vec2(D.w, E.y), vec2(A.w, D.y)),
		clr(vec2(F.x, E.z), vec2(E.w, E.y), vec2(B.w, F.y)),
		clr(vec2(H.z, I.x), vec2(E.w, H.y), vec2(H.w, I.y)),
		clr(vec2(H.x, G.z), vec2(D.w, H.y), vec2(G.w, G.y)));

	vec4 h = vec4(min(D.w, A.w), min(E.w, B.w), min(E.w, H.w), min(D.w, G.w));
	vec4 v = vec4(min(E.y, D.y), min(E.y, F.y), min(H.y, I.y), min(H.y, G.y));

	vec4 orien = GT(h + vec4(D.w, E.w, E.w, D.w), v + vec4(E.y, E.y, H.y, H.y));  // orientation
	vec4 hori  = LT(h, v) * cleared;  // horizontal edges
	vec4 vert  = GT(h, v) * cleared;  // vertical edges

	gl_FragColor = (res + 2.0 * hori + 4.0 * vert + 8.0 * orien) / 15.0;
}
