/**
 * @file EditorGraphDocumentPanel.h
 * @brief 노드 그래프를 문서로 여닫는 패널의 기반입니다. 문서 패널에 캔버스 하나를 더하고, 캔버스 컨텍스트를 문서보다 먼저 놓습니다.
 * @details 그래프 사본과 편집(고름 · 놓기 · 지우기 · 붙여 넣기 · 주석 · 되돌리기 글)은 패널이 아니라 모델(`EditorGraphEditModel` 파생)이 든다. 패널은 `EditorModelDocumentPanel<모델, EditorGraphDocumentPanel>` 이고
 *          노드와 링크를 그린 뒤 캔버스가 낸 id 를 모델에 넘긴다(차례는 `EditorNodeGraph` 의 "그래프 편집 모델과 잇기" 절).
 *          확장 모듈은 imgui-node-editor 를 정적으로 따로 링크해 모듈마다 사본과 "현재 편집기" 가 있다. 패널은 자기 .cpp 에서 본 `&ax::NodeEditor::SetCurrentEditor` 를 생성자로 넘기고
 *          캔버스가 그 사본에 편집기를 걸고 푼다(`EditorNodeGraph::ModuleBindFunction`).
 *          문서 틀이 다른 그래프 편집기(미리보기 패널인 머티리얼 그래프, 씬 컴포넌트를 고치는 기믹 그래프)는 이 기반 대신 같은 캔버스를 멤버로 든다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/Widget/EditorNodeGraph.h"

namespace sw::editor
{
    /**
     * @class EditorGraphDocumentPanel
     * @brief 노드 그래프 문서 패널의 기반입니다. 파일 머리말 참고.
     */
    class SW_EDITOR_API EditorGraphDocumentPanel : public EditorDocumentPanel
    {
    public:
        /** @brief 캔버스 컨텍스트를 놓은 뒤 문서 패널을 닫습니다. 파생 패널이 `shutdown` 을 재정의하면 이것을 부른다. */
        void shutdown() override;

    protected:
        /**
         * @param bindModuleCopy 패널 모듈의 사본에 편집기를 거는 함수입니다(`EditorNodeGraph` 생성자로 간다). nullptr 이면 안 된다.
         * @param loadPolicy · initialSize 는 `EditorDocumentPanel` 과 같습니다.
         */
        EditorGraphDocumentPanel( const EditorAssetType& type, EditorNodeGraph::ModuleBindFunction bindModuleCopy, EditorDocumentLoadPolicy loadPolicy = EditorDocumentLoadPolicy::OnOpen,
                                  EditorTextExtent initialSize = kDefaultSize );

    protected:
        EditorNodeGraph _nodeGraph; ///< 캔버스 컨텍스트. 패널마다 하나씩 소유한다
    };
} // namespace sw::editor
