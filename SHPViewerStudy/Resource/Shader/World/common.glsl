layout(std140) uniform Frame {
	mat4 u_viewProjection, u_inverseViewProjection;
	mat4 u_cascade[3];
	vec4 u_cascadeFar, u_cascadeTexel;
	vec4 u_sunDirection, u_sunColor, u_skyLight, u_groundLight;
	vec4 u_fogColor, u_zenithColor, u_up, u_earthCenter;
};
