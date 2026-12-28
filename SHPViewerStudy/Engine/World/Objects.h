#pragma once
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include "World/GlUtil.h"
#include "World/WorldCamera.h"

// 콘텐츠가 지도 위에 올리는 물체·선·글자. 위치는 모두 (경도, 위도, 높이)로 정하므로 평면과 지구에서 같은 자리에 보인다
namespace World
{
	enum class ShapeKind { Box, Sphere, Cylinder, Cone };

	struct Shape
	{
		ShapeKind  kind = ShapeKind::Box;
		glm::dvec3 lonLat{ 0.0 };                    // 가운데 위치. 높이는 해발(m)
		glm::vec3  size{ 1.0f };                     // 동서, 남북, 위아래 길이(m)
		glm::quat  rotation{ 1.0f, 0.0f, 0.0f, 0.0f }; // 그 자리의 (동, 북, 위) 축 기준 회전
		glm::vec4  color{ 1.0f };
		bool       isVisible = true;
	};
	struct Line
	{
		std::vector<glm::dvec3> points;
		bool      isOnGround = true;       // true면 점의 높이가 땅에서 잰 높이
		float     width = 4.0f;            // 화면 픽셀
		glm::vec4 color{ 1.0f };
		bool      isAlwaysVisible = false; // true면 산이나 건물에 가려져도 보임
	};
	struct Label
	{
		std::wstring text;                 // 줄바꿈 가능
		glm::dvec3 lonLat{ 0.0 };          // isOnScreen이면 화면 위치 (-1 ~ 1, 위가 +1)
		bool      isOnScreen = false;
		float     size = 20.0f;            // 글자 높이 (화면 픽셀)
		glm::vec4 color{ 1.0f };
		glm::vec2 anchor{ 0.5f, 0.0f };    // 글 상자에서 위치에 맞출 점 (0 왼쪽·아래 ~ 1 오른쪽·위)
	};

	class WorldScene;
	class Objects
	{
	public:
		int32_t Add(const Shape& shape) { return Insert(m_shapes, shape); } // 돌려준 번호로 나중에 고치거나 지움
		int32_t Add(const Line& line)   { return Insert(m_lines, line); }
		int32_t Add(const Label& label) { return Insert(m_labels, label); }
		Shape* GetShape(int32_t id) { return Find(m_shapes, id); }          // 없으면 nullptr. 고치면 다음 프레임에 반영
		Line*  GetLine(int32_t id)  { return Find(m_lines, id); }
		Label* GetLabel(int32_t id) { return Find(m_labels, id); }
		void   Remove(int32_t id)   { m_shapes.erase(id); m_lines.erase(id); m_labels.erase(id); m_isChanged = true; }
		void   Clear()              { m_shapes.clear(); m_lines.clear(); m_labels.clear(); m_isChanged = true; }
		bool   IsChanged() const    { return m_isChanged; }

	private:
		friend class WorldScene;
		template <class T> int32_t Insert(std::map<int32_t, T>& items, const T& item) { items[++m_lastId] = item; m_isChanged = true; return m_lastId; }
		template <class T> T* Find(std::map<int32_t, T>& items, int32_t id) { auto item = items.find(id); m_isChanged = true; return item == items.end() ? nullptr : &item->second; }

		// WorldScene이 부르는 그리기
		bool Create();
		void Destroy();
		void Prepare(const WorldScene& scene, const WorldCamera& camera, const WorldFrame& frame, float& nearest, float& farthest); // 카메라 기준 위치 계산, 보이는 거리 범위 넓히기
		void DrawShapes(const glm::mat4* shadowMatrix);
		void DrawOverlay(int32_t width, int32_t height); // 선과 글자

		struct Instance { glm::vec3 axis[3], position; glm::vec4 color; };
		struct Segment  { glm::vec3 from, to; glm::vec4 color; float width; };
		struct Picture  { GLuint texture = 0; int32_t width = 0, height = 0; std::wstring text; float size = 0.0f; glm::vec4 color{ 0.0f }; }; // 글자를 그려 둔 그림
		struct LabelDraw { Picture* picture; glm::vec4 position; glm::vec2 anchor; bool isOnScreen; };
		bool UpdatePicture(Picture& picture, const Label& label);

		std::map<int32_t, Shape> m_shapes;
		std::map<int32_t, Line>  m_lines;
		std::map<int32_t, Label> m_labels;
		std::map<int32_t, Picture> m_pictures;
		int32_t m_lastId = 0;
		bool    m_isChanged = false;

		Program m_shapeProgram, m_shapeShadow, m_lineProgram, m_labelProgram;
		GLuint  m_shapeVao = 0, m_shapeVertices = 0, m_shapeInstances = 0, m_lineVao = 0, m_lineBuffer = 0, m_emptyVao = 0;
		int32_t m_firstVertex[4] = {}, m_vertexCount[4] = {};
		std::vector<Instance>  m_instances[4];
		std::vector<Segment>   m_segments[2]; // 가려지는 선, 항상 보이는 선
		std::vector<LabelDraw> m_labelDraws;
		ULONG_PTR m_gdiplus = 0;
	};
}
