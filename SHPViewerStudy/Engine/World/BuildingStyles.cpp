#include <pch.h>
#include "World/BuildingStyles.h"

namespace World
{
	namespace
	{
		using Class = BuildingStyles::Class;
		const Class kUnknown{ L"자료 없음", { 150, 150, 150 } };

		// 값이 클수록 밝은 색. 색을 구분하기 어려운 사람도 밝기 차이로 읽을 수 있는 순서
		const glm::u8vec3 kSteps[7] = {
			{ 68, 24, 100 }, { 62, 73, 137 }, { 42, 112, 142 }, { 31, 152, 139 }, { 74, 193, 109 }, { 165, 219, 54 }, { 253, 231, 37 }
		};

		// 건축법 시행령 별표 1의 용도 번호를 묶은 것. 0이면 자료 없음
		int32_t FindUsageClass(int32_t usage)
		{
			switch (usage) {
			case 1: return 0;                                                     // 단독주택
			case 2: return 1;                                                     // 공동주택
			case 3: case 4: return 2;                                             // 제1종·제2종 근린생활시설
			case 7: case 14: case 15: case 16: return 3;                          // 판매, 업무, 숙박, 위락
			case 5: case 6: case 9: case 10: case 11: case 12: case 13: return 4; // 문화, 종교, 의료, 교육연구, 노유자, 수련, 운동
			case 17: case 18: case 19: return 5;                                  // 공장, 창고, 위험물
			case 0: return 7;                                                     // 자료 없음
			}
			return 6; // 그 밖
		}
	}

	// 색칠할 속성을 바꾸고 그 속성의 등급(범례)을 만듦
	void BuildingStyles::SetField(BuildingField field)
	{
		m_field = field;
		m_classes.clear();
		m_limits.clear();
		m_revision++;
		// 경계값으로 나누는 등급. 이름이 경계값보다 하나 많음
		auto makeSteps = [this](std::vector<float> limits, std::vector<std::wstring> names) {
			m_limits = std::move(limits);
			for (size_t i = 0; i < names.size(); i++) m_classes.push_back({ names[i], kSteps[i] });
		};
		switch (field) {
		case BuildingField::None: break;
		case BuildingField::Height:
			makeSteps({ 5, 10, 20, 35, 60, 100 }, { L"5m 미만", L"5 ~ 10m", L"10 ~ 20m", L"20 ~ 35m", L"35 ~ 60m", L"60 ~ 100m", L"100m 이상" });
			m_classes.push_back({ L"추정한 높이 (빗금)", { 215, 215, 215 } });
			break;
		case BuildingField::Usage:
			m_classes = { { L"단독주택", { 240, 200, 90 } }, { L"공동주택", { 226, 120, 60 } }, { L"근린생활시설", { 200, 70, 110 } }, { L"업무·판매·숙박", { 60, 110, 190 } },
				{ L"교육·의료·문화", { 70, 165, 100 } }, { L"공장·창고", { 125, 95, 170 } }, { L"그 밖", { 95, 190, 200 } }, kUnknown };
			break;
		case BuildingField::Year:
			makeSteps({ 1970, 1980, 1990, 2000, 2010, 2020 }, { L"1969년까지", L"1970년대", L"1980년대", L"1990년대", L"2000년대", L"2010년대", L"2020년부터" });
			m_classes.push_back(kUnknown);
			break;
		case BuildingField::Floors:
			makeSteps({ 2, 3, 5, 10, 20, 30 }, { L"1층", L"2층", L"3 ~ 4층", L"5 ~ 9층", L"10 ~ 19층", L"20 ~ 29층", L"30층 이상" });
			m_classes.push_back(kUnknown);
			break;
		case BuildingField::Structure: // 구조 코드의 앞자리
			m_classes = { { L"벽돌·블록", { 214, 110, 80 } }, { L"철근콘크리트", { 70, 130, 190 } }, { L"철골", { 120, 95, 170 } }, { L"철골철근콘크리트", { 70, 170, 150 } },
				{ L"나무", { 190, 150, 60 } }, { L"그 밖", { 205, 120, 170 } }, kUnknown };
			break;
		case BuildingField::TotalArea:
			makeSteps({ 100, 300, 1000, 3000, 10000, 50000 },
				{ L"100㎡ 미만", L"100 ~ 300㎡", L"300 ~ 1,000㎡", L"1,000 ~ 3,000㎡", L"3,000 ~ 1만㎡", L"1만 ~ 5만㎡", L"5만㎡ 이상" });
			m_classes.push_back(kUnknown);
			break;
		}
	}

	// 등급 하나를 보이거나 숨김
	void BuildingStyles::ShowClass(size_t index, bool isShown)
	{
		if (index >= m_classes.size() || m_classes[index].isShown == isShown) return;
		m_classes[index].isShown = isShown;
		m_revision++;
	}

	// 건물이 속한 등급 번호. 색칠하지 않거나 속성을 아직 읽지 못했으면 -1
	int32_t BuildingStyles::FindClass(const BuildingRecord& record, const BuildingFacts* facts) const
	{
		if (m_field == BuildingField::None || NeedFacts() && !facts) return -1;
		const int32_t unknown = static_cast<int32_t>(m_classes.size()) - 1;
		auto findStep = [&](float value) {
			return value <= 0.0f ? unknown : static_cast<int32_t>(std::upper_bound(m_limits.begin(), m_limits.end(), value) - m_limits.begin());
		};
		switch (m_field) {
		case BuildingField::Height:    return static_cast<int32_t>(std::upper_bound(m_limits.begin(), m_limits.end(), record.height) - m_limits.begin());
		case BuildingField::Usage:     return FindUsageClass(record.usage);
		case BuildingField::Year:      return findStep(facts->year);
		case BuildingField::Floors:    return findStep(facts->floors);
		case BuildingField::TotalArea: return findStep(facts->totalArea);
		case BuildingField::Structure: return facts->structure == 0 ? unknown : facts->structure >= 10 && facts->structure < 60 ? facts->structure / 10 - 1 : 5;
		}
		return -1;
	}

	// 건물에 입힐 색과 표시 방법. 하나씩 정한 것이 등급의 색보다 앞섬
	glm::u8vec4 BuildingStyles::GetStyle(const BuildingRecord& record, const BuildingFacts* facts) const
	{
		if (!m_single.empty()) {
			auto single = m_single.find(GetBuildingId(record));
			if (single != m_single.end()) return single->second;
		}
		if (m_field == BuildingField::None) return glm::u8vec4(0, 0, 0, kDefault);
		const int32_t index = FindClass(record, facts);
		if (index < 0) return glm::u8vec4(kUnknown.color, kSolid); // 속성을 읽는 중
		const bool isEstimated = m_field == BuildingField::Height && record.heightSource == static_cast<uint8_t>(HeightSource::Estimated);
		if (!m_classes[index].isShown || isEstimated && !m_classes.back().isShown) return glm::u8vec4(0, 0, 0, kHidden);
		return glm::u8vec4(m_classes[index].color, isEstimated ? kHatched : kSolid);
	}
}
