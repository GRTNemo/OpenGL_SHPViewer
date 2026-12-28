uniform sampler2D u_image;
in vec2 v_uv;
out vec4 fragColor;
// 글자 그림을 그대로 칠함
void main() { fragColor = texture(u_image, v_uv); }
