#pragma once
#include <string>
#include <unordered_map>
#include <GLES3/gl3.h>
#include <glm/glm.hpp>

namespace World
{
	void Log(const std::string& text); // 디버그 출력과 TileData/viewer.log에 기록
	bool HasExtension(const char* name);

	// 셰이더 프로그램. 파일 안의 #include "이름"을 풀고, 유니폼 위치를 기억해 둔다
	class Program
	{
	public:
		~Program() { Destroy(); }
		bool Create(const std::string& vertexFile, const std::string& fragmentFile, const std::string& defines = "");
		void Destroy() { if (m_id) glDeleteProgram(m_id); m_id = 0; m_locations.clear(); }
		void Use() const { glUseProgram(m_id); }
		GLint GetLocation(const char* name);
		void Set(const char* name, int value)               { glUniform1i(GetLocation(name), value); }
		void Set(const char* name, float value)             { glUniform1f(GetLocation(name), value); }
		void Set(const char* name, const glm::vec2& value)  { glUniform2f(GetLocation(name), value.x, value.y); }
		void Set(const char* name, const glm::vec3& value)  { glUniform3f(GetLocation(name), value.x, value.y, value.z); }
		void Set(const char* name, const glm::vec4& value)  { glUniform4f(GetLocation(name), value.x, value.y, value.z, value.w); }
		void Set(const char* name, const glm::mat4& value)  { glUniformMatrix4fv(GetLocation(name), 1, GL_FALSE, &value[0][0]); }
		void Set(const char* name, const glm::vec3* values, int count) { glUniform3fv(GetLocation(name), count, &values[0].x); }
		bool IsValid() const { return m_id != 0; }
	private:
		GLuint m_id = 0;
		std::unordered_map<std::string, GLint> m_locations;
	};
}
