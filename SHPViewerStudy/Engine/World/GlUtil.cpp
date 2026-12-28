#include <pch.h>
#include "World/GlUtil.h"
#include <fstream>
#include <mutex>
#include <sstream>
#include <filesystem>

namespace World
{
	void Log(const std::string& text)
	{
		static std::mutex mutex; // 타일과 땅을 읽는 스레드에서도 부름
		std::lock_guard lock(mutex);
		OutputDebugStringA((text + "\n").c_str());
		static std::ofstream file = [] { std::error_code error; std::filesystem::create_directories("TileData", error); return std::ofstream("TileData/viewer.log", std::ios::binary); }();
		file << text << std::endl;
	}

	bool HasExtension(const char* name)
	{
		GLint count = 0;
		glGetIntegerv(GL_NUM_EXTENSIONS, &count);
		for (GLint i = 0; i < count; i++) if (!strcmp(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i)), name)) return true;
		return false;
	}

	static std::string ReadSource(const std::string& name)
	{
		std::ifstream file(std::filesystem::path("Resource/Shader/World") / name, std::ios::binary);
		if (!file) { Log("셰이더 파일 없음: " + name); return ""; }
		std::string line, result;
		while (std::getline(file, line)) {
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3); // UTF-8 BOM
			if (line.rfind("#include \"", 0) == 0) result += ReadSource(line.substr(10, line.find('"', 10) - 10));
			else result += line + "\n";
		}
		return result;
	}

	bool Program::Create(const std::string& vertexFile, const std::string& fragmentFile, const std::string& defines)
	{
		Destroy();
		auto compile = [&](GLenum type, const std::string& name) {
			std::string source = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp usampler2D;\nprecision highp sampler2DArrayShadow;\n" + defines + ReadSource(name);
			const char* text = source.c_str();
			GLuint shader = glCreateShader(type);
			glShaderSource(shader, 1, &text, nullptr);
			glCompileShader(shader);
			GLint isOk = 0;
			glGetShaderiv(shader, GL_COMPILE_STATUS, &isOk);
			if (!isOk) { char message[4096] = {}; glGetShaderInfoLog(shader, sizeof(message), nullptr, message); Log("셰이더 오류 " + name + ": " + message); }
			return shader;
		};
		GLuint vertex = compile(GL_VERTEX_SHADER, vertexFile), fragment = compile(GL_FRAGMENT_SHADER, fragmentFile);
		m_id = glCreateProgram();
		glAttachShader(m_id, vertex); glAttachShader(m_id, fragment);
		glLinkProgram(m_id);
		glDeleteShader(vertex); glDeleteShader(fragment);
		GLint isOk = 0;
		glGetProgramiv(m_id, GL_LINK_STATUS, &isOk);
		if (!isOk) { char message[4096] = {}; glGetProgramInfoLog(m_id, sizeof(message), nullptr, message); Log("셰이더 연결 오류 " + vertexFile + ", " + fragmentFile + ": " + message); Destroy(); return false; }
		GLuint block = glGetUniformBlockIndex(m_id, "Frame");
		if (block != GL_INVALID_INDEX) glUniformBlockBinding(m_id, block, 0);
		return true;
	}

	GLint Program::GetLocation(const char* name)
	{
		auto found = m_locations.find(name);
		if (found != m_locations.end()) return found->second;
		return m_locations[name] = glGetUniformLocation(m_id, name);
	}
}
