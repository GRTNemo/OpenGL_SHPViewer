#ifdef LINE
in vec4 v_color;
#else
uniform vec4 u_color;
#define v_color u_color
#endif
out vec4 fragColor;
void main() { fragColor = v_color; }
