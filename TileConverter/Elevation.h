#pragma once
#include <cstdio>
#include <filesystem>
#include <vector>
#include <glm/glm.hpp>

// 전 세계 고도(ETOPO 2022)에서 잘라 낸 격자. 등고선이 없는 휴전선 부근을 채우는 데 사용
// (Tools/world/prepare_elevation.py가 만드는 파일)
class Elevation
{
public:
	bool Load(const std::filesystem::path& path)
	{
		FILE* file = nullptr;
		if (_wfopen_s(&file, path.c_str(), L"rb") || !file) return false;
		int32_t size[2]; double place[3];
		bool isOk = fread(size, 4, 2, file) == 2 && fread(place, 8, 3, file) == 3 && size[0] > 1 && size[1] > 1 && size[0] <= 100000 && size[1] <= 100000;
		if (isOk) {
			m_width = size[0]; m_height = size[1]; m_west = place[0]; m_north = place[1]; m_step = place[2];
			m_values.resize(static_cast<size_t>(m_width) * m_height);
			isOk = fread(m_values.data(), 4, m_values.size(), file) == m_values.size();
		}
		fclose(file);
		if (!isOk) m_values.clear();
		return isOk;
	}
	bool IsValid() const { return !m_values.empty(); }
	float At(double longitude, double latitude) const // 네 칸 사이를 보간, 바다는 0m
	{
		if (!IsValid()) return 0.0f;
		double x = std::clamp((longitude - m_west) / m_step - 0.5, 0.0, m_width - 1.001), y = std::clamp((m_north - latitude) / m_step - 0.5, 0.0, m_height - 1.001);
		int32_t column = static_cast<int32_t>(x), row = static_cast<int32_t>(y);
		float u = static_cast<float>(x - column), v = static_cast<float>(y - row);
		auto value = [&](int32_t c, int32_t r) { return (std::max)(m_values[static_cast<size_t>(r) * m_width + c], 0.0f); };
		return (value(column, row) * (1 - u) + value(column + 1, row) * u) * (1 - v) + (value(column, row + 1) * (1 - u) + value(column + 1, row + 1) * u) * v;
	}

private:
	std::vector<float> m_values;
	int32_t m_width = 0, m_height = 0;
	double  m_west = 0.0, m_north = 0.0, m_step = 1.0;
};
