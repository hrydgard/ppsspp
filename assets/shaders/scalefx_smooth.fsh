// Smooth output for ScaleFX, part 2 of 2: draws the lines, at the output resolution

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
uniform vec2 u_pixelDelta;
varying vec2 v_texcoord0;

// How much of the output pixel is past the line. x is the position along the edge, d the distance from it.
float coverage(vec2 line, float into, float x, float d, float scale) {
	line = floor(line * 255.0 + 0.5);
	float h;
	float slope;
	if (line.x > 225.0) {
		float start = floor((line.y + 0.5) / 3.0);
		float end = line.y - 3.0 * start;
		float side = (x < 0.5 ? start : end) - 1.0;
		h = abs(x - 0.5) * side;
		slope = side;
	} else {
		line = (line - 100.0) / 200.0;
		h = mix(line.x, line.y, x);
		slope = line.y - line.x;
	}
	return clamp((h * into - d) / sqrt(1.0 + slope * slope) * scale + 0.5, 0.0, 1.0);
}

void main() {
	vec2 pos = v_texcoord0 / u_texelDelta;
	vec2 f = fract(pos);
	vec2 center = (floor(pos) + 0.5) * u_texelDelta;
	vec2 side = vec2(f.x < 0.5 ? -1.0 : 1.0, f.y < 0.5 ? -1.0 : 1.0);
	vec2 d = min(f, 1.0 - f);
	vec2 dx = vec2(side.x * u_texelDelta.x, 0.0);
	vec2 dy = vec2(0.0, side.y * u_texelDelta.y);

	// Output pixels per subpixel. The average of x and y, which doesn't depend on how the image is rotated.
	vec2 scale2 = u_texelDelta / u_pixelDelta;
	float scale = sqrt(scale2.x * scale2.y);

	// The left and top edges are stored with the subpixel on the other side.
	vec2 lineX = texture2D(sampler0, center + min(dx, 0.0)).xy;
	vec2 lineY = texture2D(sampler0, center + min(dy, 0.0)).zw;
	float cx = coverage(lineX, side.x, f.y, d.x, scale);
	float cy = coverage(lineY, side.y, f.x, d.y, scale);

	vec3 res = texture2D(sampler1, center).rgb;
	float c = max(cx, cy);
	if (c > 0.0) {
		res = mix(res, texture2D(sampler1, center + (cx > cy ? dx : dy)).rgb, c);
	}
	gl_FragColor = vec4(res, 1.0);
}
