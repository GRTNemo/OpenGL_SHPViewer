#include <pch.h>
#include <gdiplus.h>
#include "World/Objects.h"
#include "World/WorldScene.h"
#include "PerfStats.h"

namespace World
{
	// 셰이더와 기본 도형의 정점 만들기
	bool Objects::Create()
	{
		if (!m_shapeProgram.Create("object.vert", "object.frag") || !m_shapeShadow.Create("object.vert", "empty.frag", "#define SHADOW\n")
			|| !m_lineProgram.Create("line.vert", "select.frag", "#define LINE\n") || !m_labelProgram.Create("label.vert", "label.frag")
			|| !m_panelProgram.Create("label.vert", "panel.frag")) return false;
		Gdiplus::GdiplusStartupInput input;
		Gdiplus::GdiplusStartup(&m_gdiplus, &input, nullptr);

		// 크기가 1인 상자, 공, 원기둥, 원뿔
		struct Vertex { glm::vec3 position, normal; };
		std::vector<Vertex> vertices;
		auto addQuad = [&](const Vertex& corner0, const Vertex& corner1, const Vertex& corner2, const Vertex& corner3) {
			for (const Vertex& vertex : { corner0, corner1, corner2, corner0, corner2, corner3 }) vertices.push_back(vertex);
		};
		// 지금까지 넣은 정점을 그 도형의 것으로 하고 다음 도형의 시작을 적음
		auto finishShape = [&](int32_t kind) {
			m_vertexCount[kind] = static_cast<int32_t>(vertices.size()) - m_firstVertex[kind];
			if (kind < 3) m_firstVertex[kind + 1] = static_cast<int32_t>(vertices.size());
		};

		// 상자: 축마다 마주 보는 두 면
		for (int32_t axis = 0; axis < 3; axis++) {
			for (float side : { -0.5f, 0.5f }) {
				glm::vec3 center(0.0f), sideU(0.0f), sideV(0.0f); // 면의 가운데, 면을 따라 두 방향
				center[axis] = side;
				sideU[(axis + 1) % 3] = side;
				sideV[(axis + 2) % 3] = 0.5f;
				glm::vec3 normal = center * 2.0f;
				addQuad({ center - sideU - sideV, normal }, { center + sideU - sideV, normal },
					{ center + sideU + sideV, normal }, { center - sideU + sideV, normal });
			}
		}
		finishShape(0);

		// 공: 경도와 위도로 나눈 사각형
		constexpr int32_t kColumnCount = 24, kRowCount = 12; // 둘레, 위아래로 나누는 수
		auto makeBallVertex = [&](int32_t column, int32_t row) {
			float longitude = glm::two_pi<float>() * column / kColumnCount, polar = glm::pi<float>() * row / kRowCount; // polar: 꼭대기에서 내려온 각
			glm::vec3 normal(std::cos(longitude) * std::sin(polar), std::sin(longitude) * std::sin(polar), std::cos(polar));
			return Vertex{ normal * 0.5f, normal };
		};
		for (int32_t row = 0; row < kRowCount; row++) {
			for (int32_t column = 0; column < kColumnCount; column++)
				addQuad(makeBallVertex(column, row), makeBallVertex(column, row + 1), makeBallVertex(column + 1, row + 1), makeBallVertex(column + 1, row));
		}
		finishShape(1);

		for (float top : { 0.5f, 0.0f }) { // 윗면 반지름: 원기둥, 원뿔
			for (int32_t column = 0; column < kColumnCount; column++) {
				float angle0 = glm::two_pi<float>() * column / kColumnCount, angle1 = glm::two_pi<float>() * (column + 1) / kColumnCount;
				glm::vec3 around0(std::cos(angle0), std::sin(angle0), 0.0f), around1(std::cos(angle1), std::sin(angle1), 0.0f); // 둘레의 두 방향
				glm::vec3 up(0.0f, 0.0f, 0.5f), slope(0.0f, 0.0f, 0.5f - top); // slope: 원뿔의 옆면이 위로 기운 만큼
				// 옆면, 바닥, 윗면
				addQuad({ around0 * 0.5f - up, glm::normalize(around0 + slope) }, { around1 * 0.5f - up, glm::normalize(around1 + slope) },
					{ around1 * top + up, glm::normalize(around1 + slope) }, { around0 * top + up, glm::normalize(around0 + slope) });
				for (const glm::vec3& position : { -up, around1 * 0.5f - up, around0 * 0.5f - up }) vertices.push_back({ position, { 0.0f, 0.0f, -1.0f } });
				for (const glm::vec3& position : { up, around0 * top + up, around1 * top + up }) vertices.push_back({ position, { 0.0f, 0.0f, 1.0f } });
			}
			finishShape(top > 0.0f ? 2 : 3);
		}

		// 정점 버퍼. 물체마다 다른 값은 그릴 때 연결
		glGenVertexArrays(1, &m_shapeVao);
		glBindVertexArray(m_shapeVao);
		glGenBuffers(1, &m_shapeVertices);
		glBindBuffer(GL_ARRAY_BUFFER, m_shapeVertices);
		glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_STATIC_DRAW);
		for (GLuint i = 0; i < 2; i++) {
			glEnableVertexAttribArray(i);
			glVertexAttribPointer(i, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(i * sizeof(glm::vec3)));
		}
		glGenBuffers(1, &m_shapeInstances);
		glGenVertexArrays(1, &m_lineVao);
		glGenBuffers(1, &m_lineBuffer);
		glGenVertexArrays(1, &m_emptyVao);
		glBindVertexArray(0);
		return true;
	}

	// GPU 자원과 GDI+ 정리
	void Objects::Destroy()
	{
		for (auto& [id, picture] : m_pictures) glDeleteTextures(1, &picture.texture);
		m_pictures.clear();
		const GLuint arrays[] = { m_shapeVao, m_lineVao, m_emptyVao }, buffers[] = { m_shapeVertices, m_shapeInstances, m_lineBuffer };
		glDeleteVertexArrays(3, arrays);
		glDeleteBuffers(3, buffers);
		m_shapeProgram.Destroy();
		m_shapeShadow.Destroy();
		m_lineProgram.Destroy();
		m_labelProgram.Destroy();
		m_panelProgram.Destroy();
		if (m_gdiplus) Gdiplus::GdiplusShutdown(m_gdiplus);
		m_gdiplus = 0;
	}

	// 이번 프레임에 그릴 것을 카메라 기준 위치로 모으고, 보이는 거리 범위(nearest ~ farthest)를 넓힘
	void Objects::Prepare(const WorldScene& scene, const WorldCamera& camera, const WorldFrame& frame, float& nearest, float& farthest)
	{
		m_isChanged = false;
		for (auto& instances : m_instances) instances.clear();
		for (auto& segments : m_segments) segments.clear();
		m_labelDraws.clear();

		// 도형
		for (const auto& [id, shape] : m_shapes) {
			if (!shape.isVisible) continue;
			glm::mat3 turn = glm::mat3(frame.GetAxes(shape.lonLat)) * glm::mat3_cast(shape.rotation);
			Instance instance;
			for (int32_t i = 0; i < 3; i++) instance.axis[i] = turn[i] * shape.size[i];
			instance.position = glm::vec3(frame.ToWorld(shape.lonLat) - camera.m_eye);
			instance.color = shape.color;
			m_instances[static_cast<int32_t>(shape.kind)].push_back(instance);
			float distance = glm::length(instance.position), radius = glm::length(shape.size) * 0.5f; // radius: 도형을 감싸는 공의 반지름
			if (glm::dot(instance.position, glm::vec3(camera.m_forward)) > -radius) nearest = (std::min)(nearest, (std::max)(distance - radius, 0.4f));
			farthest = (std::max)(farthest, distance + radius);
		}

		// 선: 이웃한 점을 한 마디씩 이음. 지구 뒤편의 마디는 뺌
		for (const auto& [id, line] : m_lines) {
			std::vector<Segment>& segments = m_segments[line.isAlwaysVisible ? 1 : 0];
			glm::vec3 previous(0.0f);
			bool isPreviousVisible = false;
			for (size_t i = 0; i < line.points.size(); i++) {
				glm::dvec3 point = line.points[i];
				if (line.isOnGround) point.z += scene.GetGroundHeight(point.x, point.y);
				glm::dvec3 world = frame.ToWorld(point);
				const bool isVisible = !frame.m_isGlobe || !scene.IsBeyondHorizon(world);
				glm::vec3 position(world - camera.m_eye);
				if (i > 0 && (isVisible || isPreviousVisible)) {
					segments.push_back({ previous, position, line.color, line.width });
					glm::vec3 along = position - previous;
					float ratio = glm::clamp(-glm::dot(previous, along) / (std::max)(glm::dot(along, along), 1e-6f), 0.0f, 1.0f); // 마디에서 카메라와 가장 가까운 곳
					nearest = (std::min)(nearest, (std::max)(glm::length(previous + along * ratio), 1.0f));
					farthest = (std::max)(farthest, glm::length(position));
				}
				previous = position;
				isPreviousVisible = isVisible;
			}
		}

		for (auto picture = m_pictures.begin(); picture != m_pictures.end(); ) { // 지운 글자의 그림 정리
			if (m_labels.count(picture->first) || m_panels.count(picture->first)) { ++picture; continue; }
			glDeleteTextures(1, &picture->second.texture);
			picture = m_pictures.erase(picture);
		}
		// 글자
		for (const auto& [id, label] : m_labels) {
			Picture& picture = m_pictures[id];
			if (!UpdatePicture(picture, label.text, label.size, label.color, 0.5f)) continue;
			glm::vec4 position(glm::vec2(label.lonLat), 0.0f, 0.0f);
			if (!label.isOnScreen) {
				glm::dvec3 world = frame.ToWorld(label.lonLat);
				if (frame.m_isGlobe && scene.IsBeyondHorizon(world)) continue;
				position = glm::vec4(glm::vec3(world - camera.m_eye), 1.0f);
				if (glm::dot(glm::vec3(position), glm::vec3(camera.m_forward)) <= 0.0f) continue;
			}
			m_labelDraws.push_back({ &picture, position, label.anchor, label.isOnScreen });
		}
	}

	// 글자를 어두운 테두리와 함께 그림으로 만들어 텍스처로 올림. 글이 그대로면 다시 만들지 않음
	bool Objects::UpdatePicture(Picture& picture, const std::wstring& text, float size, const glm::vec4& color, float align)
	{
		if (text.empty()) return false;
		if (picture.texture && picture.text == text && picture.size == size && picture.color == color && picture.align == align) return true;
		using namespace Gdiplus;
		FontFamily family(L"맑은 고딕");
		GraphicsPath path;
		StringFormat format;
		format.SetAlignment(align < 0.25f ? StringAlignmentNear : align > 0.75f ? StringAlignmentFar : StringAlignmentCenter);
		path.AddString(text.c_str(), -1, &family, FontStyleBold, size, PointF(0.0f, 0.0f), &format);
		RectF bounds;
		path.GetBounds(&bounds);
		const float margin   = (std::max)(3.0f, size * 0.2f); // 테두리가 잘리지 않게 둘레에 두는 자리
		const int32_t width  = static_cast<int32_t>(std::ceil(bounds.Width + margin * 2.0f));
		const int32_t height = static_cast<int32_t>(std::ceil(bounds.Height + margin * 2.0f));
		if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return false;
		Matrix move(1.0f, 0.0f, 0.0f, 1.0f, margin - bounds.X, margin - bounds.Y);
		path.Transform(&move);

		// 테두리를 그리고 그 위에 글자를 채움
		Bitmap bitmap(width, height, PixelFormat32bppPARGB);
		Graphics graphics(&bitmap);
		graphics.SetSmoothingMode(SmoothingModeAntiAlias);
		auto toByte = [](float value) { return static_cast<BYTE>(glm::clamp(value, 0.0f, 1.0f) * 255.0f); };
		Pen outline(Color(200, 15, 20, 28), (std::max)(2.5f, size * 0.16f));
		outline.SetLineJoin(LineJoinRound);
		SolidBrush fill(Color(toByte(color.a), toByte(color.r), toByte(color.g), toByte(color.b)));
		graphics.DrawPath(&outline, &path);
		graphics.FillPath(&fill, &path);

		// GDI+의 BGRA를 텍스처의 RGBA로 바꿈
		std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
		BitmapData data;
		Rect area(0, 0, width, height);
		if (bitmap.LockBits(&area, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return false;
		for (int32_t y = 0; y < height; y++) {
			for (int32_t x = 0; x < width; x++) {
				const uint8_t* from = static_cast<const uint8_t*>(data.Scan0) + static_cast<ptrdiff_t>(y) * data.Stride + x * 4;
				uint8_t* to = &pixels[(static_cast<size_t>(y) * width + x) * 4];
				to[0] = from[2];
				to[1] = from[1];
				to[2] = from[0];
				to[3] = from[3];
			}
		}
		bitmap.UnlockBits(&data);
		if (!picture.texture) glGenTextures(1, &picture.texture);
		glBindTexture(GL_TEXTURE_2D, picture.texture);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		picture.width  = width;
		picture.height = height;
		picture.text   = text;
		picture.size   = size;
		picture.color  = color;
		picture.align  = align;
		return true;
	}

	// 도형을 종류마다 한 번에 그림. shadowMatrix가 있으면 그림자 맵에 그림
	void Objects::DrawShapes(const glm::mat4* shadowMatrix)
	{
		Program& program = shadowMatrix ? m_shapeShadow : m_shapeProgram;
		program.Use();
		if (shadowMatrix) program.Set("u_shadowMatrix", *shadowMatrix);
		else              program.Set("u_shadowMap", 3);
		glBindVertexArray(m_shapeVao);
		glBindBuffer(GL_ARRAY_BUFFER, m_shapeInstances);
		for (int32_t kind = 0; kind < 4; kind++) {
			const std::vector<Instance>& instances = m_instances[kind];
			if (instances.empty()) continue;
			glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(Instance), instances.data(), GL_STREAM_DRAW);
			for (GLuint i = 0; i < 5; i++) { // Instance의 축 3개, 위치, 색
				glEnableVertexAttribArray(2 + i);
				glVertexAttribPointer(2 + i, i < 4 ? 3 : 4, GL_FLOAT, GL_FALSE, sizeof(Instance), reinterpret_cast<void*>(i * sizeof(glm::vec3)));
				glVertexAttribDivisor(2 + i, 1);
			}
			glDrawArraysInstanced(GL_TRIANGLES, m_firstVertex[kind], m_vertexCount[kind], static_cast<GLsizei>(instances.size()));
			PerfStats::Get().AddDraw(GL_TRIANGLES, m_vertexCount[kind] * static_cast<int32_t>(instances.size()));
		}
	}

	// 상자의 왼쪽 아래를 픽셀에 맞춰 구함
	glm::vec2 Objects::GetCorner(const Panel& panel, const glm::vec2& viewport)
	{
		return glm::floor((panel.position * 0.5f + 0.5f) * viewport + panel.offset - panel.anchor * panel.size + 0.5f);
	}

	// 나중에 만든 상자부터 살펴 그 위치를 덮는 것을 찾음
	int32_t Objects::FindPanel(const glm::vec2& position, const glm::vec2& viewport) const
	{
		const glm::vec2 pixel = (position * 0.5f + 0.5f) * viewport;
		for (auto item = m_panels.rbegin(); item != m_panels.rend(); ++item) { // 나중에 만든 것이 위
			const Panel& panel = item->second;
			const glm::vec2 inside = pixel - GetCorner(panel, viewport);
			if ((panel.isButton || panel.isBlocking) && panel.isVisible && inside.x >= 0.0f && inside.y >= 0.0f && inside.x < panel.size.x && inside.y < panel.size.y) return item->first;
		}
		return 0;
	}

	// 강조할 단추가 바뀌었으면 다시 그리게 함
	void Objects::SetActiveButtons(int32_t hoveredId, int32_t pressedId)
	{
		if (m_hoveredButton == hoveredId && m_pressedButton == pressedId) return;
		m_hoveredButton = hoveredId;
		m_pressedButton = pressedId;
		m_isChanged     = true;
	}

	// 광선을 도형의 크기가 1인 좌표로 옮겨 공이나 상자와 만나는 거리를 구함
	int32_t Objects::FindShape(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double& distance) const
	{
		int32_t found = 0;
		for (const auto& [id, shape] : m_shapes) {
			if (!shape.isVisible || shape.size.x <= 0.0f || shape.size.y <= 0.0f || shape.size.z <= 0.0f) continue;
			const glm::dmat3 toLocal = glm::transpose(frame.GetAxes(shape.lonLat) * glm::dmat3(glm::mat3_cast(shape.rotation)));
			const glm::dvec3 start   = toLocal * (origin - frame.ToWorld(shape.lonLat)) / glm::dvec3(shape.size);
			const glm::dvec3 step    = toLocal * direction / glm::dvec3(shape.size); // 1m 갈 때 움직이는 양
			double nearHit = 0.0;
			if (shape.kind == ShapeKind::Sphere) {
				const double squared = glm::dot(step, step), half = glm::dot(start, step);
				const double inside  = half * half - squared * (glm::dot(start, start) - 0.25);
				if (inside < 0.0) continue;
				nearHit = (-half - std::sqrt(inside)) / squared;
			}
			else {
				double farHit = distance;
				for (int32_t axis = 0; axis < 3; axis++) {
					const double speed = std::abs(step[axis]) < 1e-12 ? 1e-12 : step[axis];
					const double first = (-0.5 - start[axis]) / speed, second = (0.5 - start[axis]) / speed;
					nearHit = (std::max)(nearHit, (std::min)(first, second));
					farHit  = (std::min)(farHit, (std::max)(first, second));
				}
				if (nearHit > farHit) continue;
			}
			if (nearHit <= 0.0 || nearHit >= distance) continue; // 카메라가 들어가 있거나 뒤에 있는 것은 뺌
			distance = nearHit;
			found    = id;
		}
		return found;
	}

	// 글을 그려 둔 그림 한 장을 그림
	void Objects::DrawPicture(const LabelDraw& label)
	{
		glBindTexture(GL_TEXTURE_2D, label.picture->texture);
		m_labelProgram.Set("u_position", label.position);
		m_labelProgram.Set("u_box", glm::vec4(static_cast<float>(label.picture->width), static_cast<float>(label.picture->height),
			label.anchor.x, label.anchor.y));
		glDrawArrays(GL_TRIANGLES, 0, 6);
		PerfStats::Get().AddDraw(GL_TRIANGLES, 6);
	}

	// 상자를 그리고 그 안에 글을 그림
	void Objects::DrawPanel(const Panel& panel, int32_t id, const glm::vec2& viewport)
	{
		if (!panel.isVisible || panel.size.x <= 0.0f || panel.size.y <= 0.0f) return;
		const glm::vec2 corner = GetCorner(panel, viewport);
		const float brightness = !panel.isButton || (id != m_hoveredButton && id != m_pressedButton) ? 1.0f : id == m_pressedButton ? 0.7f : 1.35f;
		m_panelProgram.Use();
		m_panelProgram.Set("u_viewport", viewport);
		m_panelProgram.Set("u_position", glm::vec4(corner / viewport * 2.0f - 1.0f, 0.0f, 0.0f));
		m_panelProgram.Set("u_box", glm::vec4(panel.size, 0.0f, 0.0f));
		m_panelProgram.Set("u_color", panel.color);
		m_panelProgram.Set("u_barColor", panel.barColor);
		m_panelProgram.Set("u_borderColor", panel.borderColor);
		m_panelProgram.Set("u_shape", glm::vec4(glm::clamp(panel.bar, 0.0f, 1.0f), panel.borderWidth,
			glm::clamp(panel.radius, 0.0f, (std::min)(panel.size.x, panel.size.y) * 0.5f), brightness));
		glDrawArrays(GL_TRIANGLES, 0, 6);
		PerfStats::Get().AddDraw(GL_TRIANGLES, 6);

		Picture& picture = m_pictures[id];
		glActiveTexture(GL_TEXTURE2);
		if (!UpdatePicture(picture, panel.text, panel.textSize, panel.textColor, panel.textAnchor.x)) return;
		const float padding   = (std::min)(10.0f, panel.size.y * 0.15f); // 글과 상자 가장자리 사이 (픽셀)
		const glm::vec2 place = corner + padding + panel.textAnchor * (panel.size - padding * 2.0f);
		m_labelProgram.Use();
		DrawPicture({ &picture, glm::vec4(place / viewport * 2.0f - 1.0f, 0.0f, 0.0f), panel.textAnchor, true });
	}

	// 선, 지도의 글자, 화면 상자, 화면에 붙인 글자 순서로 겹쳐 그림
	void Objects::DrawOverlay(int32_t width, int32_t height)
	{
		if (m_segments[0].empty() && m_segments[1].empty() && m_labelDraws.empty() && m_panels.empty()) return;
		const glm::vec2 viewport(static_cast<float>(width), static_cast<float>(height));
		glDisable(GL_CULL_FACE);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		m_lineProgram.Use();
		m_lineProgram.Set("u_viewport", viewport);
		glBindVertexArray(m_lineVao);
		glBindBuffer(GL_ARRAY_BUFFER, m_lineBuffer);
		for (int32_t i = 0; i < 2; i++) { // 가려지는 선, 항상 보이는 선
			const std::vector<Segment>& segments = m_segments[i];
			if (segments.empty()) continue;
			if (i == 1) glDisable(GL_DEPTH_TEST);
			glBufferData(GL_ARRAY_BUFFER, segments.size() * sizeof(Segment), segments.data(), GL_STREAM_DRAW);
			const GLint sizes[] = { 3, 3, 4, 1 }; // Segment의 양 끝, 색, 두께
			size_t offset = 0;
			for (GLuint j = 0; j < 4; j++) {
				glEnableVertexAttribArray(j);
				glVertexAttribPointer(j, sizes[j], GL_FLOAT, GL_FALSE, sizeof(Segment), reinterpret_cast<void*>(offset));
				glVertexAttribDivisor(j, 1);
				offset += sizes[j] * sizeof(float);
			}
			glDrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(segments.size()));
			PerfStats::Get().AddDraw(GL_TRIANGLES, static_cast<int32_t>(segments.size()) * 6);
		}

		glDisable(GL_DEPTH_TEST);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // 글자 그림은 투명도가 이미 곱해져 있음
		m_labelProgram.Use();
		m_labelProgram.Set("u_viewport", viewport);
		m_labelProgram.Set("u_image", 2);
		glBindVertexArray(m_emptyVao);
		glActiveTexture(GL_TEXTURE2);
		for (const LabelDraw& label : m_labelDraws) if (!label.isOnScreen) DrawPicture(label);
		for (const auto& [id, panel] : m_panels) DrawPanel(panel, id, viewport);
		m_labelProgram.Use();
		for (const LabelDraw& label : m_labelDraws) if (label.isOnScreen) DrawPicture(label);
		glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST);
		glEnable(GL_CULL_FACE);
	}
}
