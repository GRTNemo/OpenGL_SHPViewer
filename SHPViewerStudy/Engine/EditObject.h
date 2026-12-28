#pragma once
#include <glm/gtc/type_ptr.hpp>
#include <unordered_map>
#include "VertexBuffer.h"
#include "UI/UIState.h"
#include "Layer.h"

class EditObject {
private:
	bool     m_isEdittingObject = false;   // 객체 편집 모드 여부
	UIState* m_uiState          = nullptr; // UI 버튼 토글 상태
	int32_t* m_pickingLayerId   = nullptr; // 피킹한 객체의 레이어 아이디
	int32_t* m_pickingObjectId  = nullptr; // 피킹한 객체의 아이디, 이전 피킹과 현재 피킹 객체가 같은지 아닌지 판별 시 사용하기 위해 저장
	int32_t* m_pickingNodeId    = nullptr; // 피킹한 객체의 노드 아이디
	const std::unordered_map<int32_t, int32_t>* m_layerIdToIndex = nullptr;

	OverlayMesh m_editOverlay;   // 편집 중인 오브젝트
	OverlayMesh m_createOverlay; // 생성 중인 오브젝트

	Transform   m_editTransform; // 편집 중인 객체의 변환 정보
	std::vector<Vertex>   m_transformVertices; // 면 vertex
	std::vector<uint32_t> m_transformPolygonIndices;
	std::vector<uint32_t> m_transformLineIndices;
	DrawInfo m_transformPolygonInfo; // 편집하는 객체의 면   DrawInfo
	DrawInfo m_transformLineInfo;    // 편집하는 객체의 라인 DrawInfo
	glm::dvec3 m_editCenter;
	int32_t m_editLayerId  = -1; // 편집 중인 객체 (커서가 가리키는 객체와 별개)
	int32_t m_editObjectId = -1; // 편집 중인 객체의 ID
	int32_t m_editNodeId   = -1; // 편집 중인 객체가 들어 있는 쿼드트리 노드
	std::vector<Vertex> m_editOriginalVertices;
	std::vector<Vertex> m_editOriginalLineVertices;

	// 객체 생성 시 사용
	std::vector<Vertex>   m_createVertices;
	std::vector<uint32_t> m_createPolygonIndices;
	std::vector<uint32_t> m_createLineIndices;
	glm::dvec3 m_createCenter;

	//std::vector<glm::dvec2> m_createPoint;
	int32_t m_createLayerId = -1;
	double m_createHeight;


	Layer* ResolveLayer(std::vector<std::unique_ptr<Layer>>& layers, int32_t layerId) const;

public:
	void Init(UIState* uiState, int32_t* pickingLayerId, int32_t* pickingObjectId, int32_t* pickingNodeId, const std::unordered_map<int32_t, int32_t>* layerIdToIndex);
	void Shutdown() { m_editOverlay.Shutdown(); m_createOverlay.Shutdown(); }
	void DrawEditObject(GLint colorMultiplierLocation) { if (m_uiState->isEditObjectMode && m_isEdittingObject) m_editOverlay.Draw(colorMultiplierLocation); }
	void SetIsEditting(bool value) { m_isEdittingObject = value; }
	bool HasUnsavedEdit() const; // 저장하지 않은 이동/회전/스케일이 있는지
	bool HasPickedObject() const { return *m_pickingLayerId != -1 && *m_pickingObjectId != -1; } // 커서가 객체를 가리키는지

	// 커서가 편집 중인 객체를 가리키는지
	bool IsEditTargetPicked() const { return m_isEdittingObject && *m_pickingLayerId == m_editLayerId && *m_pickingObjectId == m_editObjectId; }

	// 피킹 대상을 편집 중인 객체로 되돌림
	void RestoreEditTarget()
	{
		*m_pickingLayerId  = m_editLayerId;
		*m_pickingObjectId = m_editObjectId;
		*m_pickingNodeId   = m_editNodeId;
	}

	// 객체 편집
	void SetEditObject(std::vector<std::unique_ptr<Layer>>& layers);
	void UpdateEditObject();
	void MoveObject  (glm::dvec3& moveDelta);
	void RotateObject(glm::dvec3& moveDelta);
	void ScaleObject (glm::dvec3& scaleDelta);
	void SaveEditObject(std::vector<std::unique_ptr<Layer>>& layers);
	void CancelEditObject();

	void CreateObject(int32_t shape, std::vector<std::unique_ptr<Layer>>& layers, int32_t hitLayerId, glm::dvec3 createPos);
	void UpdateCreateObject(glm::dvec3 pickingPos);
	void DrawCreateObject(GLint colorMultiplierLocation) { if (m_uiState->isCreateObjectMode) m_createOverlay.Draw(colorMultiplierLocation); }
	void SaveCreateObject(std::vector<std::unique_ptr<Layer>>& layers);
	void CancelCreateObject(); // 객체 생성 취소, 미리보기 정리
	void DeleteObject(std::vector<std::unique_ptr<Layer>>& layers);
};