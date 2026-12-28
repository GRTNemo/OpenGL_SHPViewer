#pragma once
#include <string>
#include <unordered_map>
#include <GLES3/gl3.h>
#include <glm/glm.hpp>

namespace World
{
	void Log(const std::string& text); // 디버그 출력과 TileData/viewer.log에 기록
	bool HasExtension(const char* name); // GPU가 그 OpenGL ES 확장을 지원하는지

	// 셰이더 프로그램. 파일 안의 #include "이름"을 풀고, 유니폼 위치를 기억해 둔다
	class Program
	{
	public:
		~Program() { Destroy(); }
		bool Create(const std::string& vertexFile, const std::string& fragmentFile, const std::string& defines = ""); // defines: 소스 앞에 붙일 #define 줄들
		void Destroy() { if (m_id) glDeleteProgram(m_id); m_id = 0; m_locations.clear(); }
		void Use() const { glUseProgram(m_id); }
		GLint GetLocation(const char* name); // 유니폼 위치. 없는 이름이면 -1
		// 유니폼 값 넣기. 먼저 Use를 불러야 함
		void Set(const char* name, int value)               { glUniform1i(GetLocation(name), value); }
		void Set(const char* name, float value)             { glUniform1f(GetLocation(name), value); }
		void Set(const char* name, const glm::vec2& value)  { glUniform2f(GetLocation(name), value.x, value.y); }
		void Set(const char* name, const glm::vec3& value)  { glUniform3f(GetLocation(name), value.x, value.y, value.z); }
		void Set(const char* name, const glm::vec4& value)  { glUniform4f(GetLocation(name), value.x, value.y, value.z, value.w); }
		void Set(const char* name, const glm::mat4& value)  { glUniformMatrix4fv(GetLocation(name), 1, GL_FALSE, &value[0][0]); }
		void Set(const char* name, const glm::vec3* values, int count) { glUniform3fv(GetLocation(name), count, &values[0].x); }
		void Set(const char* name, const glm::vec4* values, int count) { glUniform4fv(GetLocation(name), count, &values[0].x); }
		bool IsValid() const { return m_id != 0; }
	private:
		GLuint m_id = 0; // OpenGL 프로그램 번호. 0이면 아직 만들지 않음
		std::unordered_map<std::string, GLint> m_locations; // 유니폼 이름 -> 위치
	};
}
