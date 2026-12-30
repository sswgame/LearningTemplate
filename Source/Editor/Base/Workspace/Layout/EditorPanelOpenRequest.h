/**
 * @file EditorPanelOpenRequest.h
 * @brief 패널 열기 요청 하나의 값입니다(`EditorPanelRequestSubsystem` 이 쌓고 메뉴 막대가 꺼내 연다). 서브시스템 헤더 없이 읽히도록 값만 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Editor/Base/Workspace/Asset/EditorAssetType.h"

namespace sw::editor
{
    /** @brief 패널 열기 요청 하나입니다. 패널 id · 문서 종류 · 문서 경로 중 하나만 채웁니다(`EditorPanelRequestSubsystem::requestOpenPanelByID` · `requestOpenDocumentPanel` · `requestOpenPanelForDocument`). */
    struct EditorPanelOpenRequest
    {
        string          _panelID;            ///< 등록 id(`T::kPanelID`) 또는 실행 중에 들어온 id
        EditorAssetType _documentType{};     ///< 이 종류의 문서를 여는 도구 패널. 비면 id 로 연다
        bool            _bFloat{ SW_FALSE }; ///< 도킹을 풀고 메인 창 밖으로 옮긴다 — ImGui 가 그 패널을 제 OS 창(보조 뷰포트)으로 띄운다
        string          _documentPath{};     ///< 이 에셋 id 를 문서로 받는 패널. 차 있으면 앞 두 칸 대신 이것으로 찾고, 받는 패널이 없으면 아무 창도 열지 않는다
    };
} // namespace sw::editor
