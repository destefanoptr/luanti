#define currentFrame texture0

uniform sampler2D currentFrame;
// Camera rotation during the frame, in camera-plane units at the screen center.
uniform vec2 motionBlur;
// Tangent of half the horizontal and vertical field of view.
uniform vec2 motionBlurTanHalfFov;

CENTROID_ VARYING_ mediump vec2 varTexCoord;

void main(void)
{
	vec2 uv = varTexCoord.st;
	vec2 tanHalf = max(motionBlurTanHalfFov, vec2(1e-4));
	vec2 p = (uv * 2.0 - 1.0) * tanHalf;

	// Screen-space motion field of a small camera rotation. The blur smears
	// along this vector, so straight edges blur in the direction of the turn.
	vec2 shiftCam = vec2(
		motionBlur.x * (1.0 + p.x * p.x) + motionBlur.y * p.x * p.y,
		motionBlur.y * (1.0 + p.y * p.y) + motionBlur.x * p.x * p.y);
	vec2 shift = shiftCam / (2.0 * tanHalf);
	float shiftLen = length(shift);

	vec3 color = texture2D(currentFrame, uv).rgb;

	if (shiftLen > 0.0005) {
		// Keep fast flicks readable.
		const float MAX_SHIFT = 0.05;
		if (shiftLen > MAX_SHIFT)
			shift *= MAX_SHIFT / shiftLen;

		const int SAMPLES = 6;
		vec3 sum = color;
		for (int i = 1; i <= SAMPLES; i++) {
			float t = float(i) / float(SAMPLES);
			vec2 offset = shift * (0.5 * t);
			sum += texture2D(currentFrame, clamp(uv + offset, 0.0, 1.0)).rgb;
			sum += texture2D(currentFrame, clamp(uv - offset, 0.0, 1.0)).rgb;
		}
		color = sum / float(SAMPLES * 2 + 1);
	}

	gl_FragColor = vec4(color, 1.0);
}
