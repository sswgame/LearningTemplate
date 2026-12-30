/**
 * @file DialogueGraphEditModel.h
 * @brief 대화 그래프 창의 편집 모델 — 그래프 사본, 읽기 · 쓰기, 노드 · 화자 · 선택지 편집 명령입니다. ImGui 를 모릅니다.
 * @details 고름 · 놓기 · 주석 · 복사와 되돌리기 글은 기반(`EditorGraphAssetEditModel`)이 든다. 핀 번호는 파일에 실리는 계약이라 해석의 원본이 `DialogueGraphAsset` 하나다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;

    /**
     * @class DialogueGraphEditModel
     * @brief 대화 그래프 창의 편집 모델입니다. 파일 머리말 참고.
     */
    class DialogueGraphEditModel final : public EditorGraphAssetEditModel<DialogueGraphAsset>
    {
    public:
        /** @brief 새 화자의 이름입니다(새 그래프의 첫 화자 · 창의 화자 더하기). */
        static constexpr const utf8* kNewSpeakerName = "Speaker";

        // ------------------------------------------------------------------------------
        // 캔버스 편집: 창이 든 사본을 고치고 그리기 끝의 `publishEdit` 가 알린다
        // ------------------------------------------------------------------------------
        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override;
        /** @brief 핀 번호를 풉니다. 이 그래프의 핀이 아니면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, bool& outbInput ) const;
        /** @brief 새 링크 번호로 두 핀을 잇습니다(`linkPins`). */
        void connectPins( uint32 fromPin, uint32 toPin ) { linkPins( _graph, getEditRecorder(), computeNextLinkID(), fromPin, toPin ); }
        /** @brief 종류 @p type 의 노드를 더하고 고릅니다. @p canvasPosition 이 비면 `makeNewNode` 가 정한 자리에 놓는다. */
        void addNode( DialogueAssetNodeType type, const optional<float2>& canvasPosition );
        /** @brief 그래프를 새 문서의 예시로 되돌리고 고름을 비웁니다. */
        void resetToDefault();

        /** @brief 그래프를 @p path 에 씁니다. 실패하면 커맨드가 오류를 남기고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, string_view path ) const;

        // ------------------------------------------------------------------------------
        // 편집 명령: 고친 뒤 이 명령이 정한 되돌리기 이름으로 @p recorder 에 알린다(감사 E-16, 창은 알림 · 이름을 모른다)
        // ------------------------------------------------------------------------------
        /**
         * @brief 핀 @p fromPin → @p toPin 링크(번호 @p linkID)를 더하고 "Link Dialogue Nodes" 로 알립니다.
         * @details 출력 핀은 링크 하나만 가진다. @p fromPin 에서 이미 나간 링크가 있으면 더하지 않고 그 링크를 @p toPin 으로 옮긴다(같은 대상이면 알리지 않는다).
         */
        static void linkPins( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 linkID, uint32 fromPin, uint32 toPin );
        /** @brief 화자 @p speakerID 의 이름을 @p name 으로 정하고 "Rename Dialogue Speaker" 로 알립니다. 없는 id 면 고치지 않고 false 입니다. */
        static bool renameSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 speakerID, string_view name );
        /** @brief 새 id(지금 가장 큰 id + 1)로 화자를 더하고 "Add Dialogue Speaker" 로 알립니다. 새 화자 id 입니다. */
        static uint32 addSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, string_view name );
        /** @brief 화자를 지우고 "Remove Dialogue Speaker" 로 알립니다. 그 화자를 쓰던 노드는 화자 없음이 된다(없는 id 를 가리킨 채 남으면 읽기 오류다). */
        static void removeSpeaker( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, uint32 speakerID );
        /** @brief 노드 대사를 @p text 로 정하고 "Edit Dialogue Node" 로 알립니다. 칸을 고치는 프레임마다 불러도 된다 — 문서 창의 상호작용 구간이 놓을 때 한 단계로 묶는다. */
        static void setNodeText( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view text );
        /** @brief 노드 조건식을 @p condition 으로 정하고 "Edit Dialogue Node" 로 알립니다. */
        static void setNodeCondition( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view condition );
        /** @brief 선택지 @p choiceIndex 의 글을 @p text 로 정하고 "Edit Dialogue Node" 로 알립니다. 범위 밖이면 고치지 않고 false 입니다. */
        static bool setChoiceText( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, size_t choiceIndex, string_view text );
        /** @brief 노드의 화자를 @p speakerID 로 정하고 "Edit Dialogue Node" 로 알립니다. */
        static void setNodeSpeaker( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, uint32 speakerID );
        /** @brief 노드의 동작 명령을 @p command 로 정하고 "Edit Dialogue Node" 로 알립니다. */
        static void setNodeActionCommand( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view command );
        /**
         * @brief 선택지 @p choiceIndex 를 지우고 "Edit Dialogue Node" 로 알립니다. 범위 밖이면 고치지도 알리지도 않는다.
         * @details 그 선택지에서 나가던 링크도 지우고, 뒤 선택지의 링크는 한 칸 당겨 같은 선택지를 가리키게 한다.
         */
        static void removeChoice( DialogueGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, DialogueAssetNode& inoutNode, size_t choiceIndex );
        /** @brief 선택지 @p text 를 끝에 더하고 "Edit Dialogue Node" 로 알립니다. */
        static void addChoice( DialogueAssetNode& inoutNode, const DocumentEditRecorder& recorder, string_view text );

        /** @brief 그래프를 새 문서의 예시(시작 · 대사 · 선택 · 동작 · 끝)로 바꿉니다. */
        static void makeDefaultGraph( DialogueGraphAsset& outGraph );
        /** @brief 노드 특성 테이블의 기본값(본문, 선택지)으로 채운 새 노드를 만듭니다. 화자는 없음이다. */
        static DialogueAssetNode makeNode( DialogueAssetNodeType type, uint32 nodeID );
        /** @brief @p graph 에 더할 새 노드 @p nodeID 입니다. 위치는 번호로 어긋나게 놓아 겹치지 않게 합니다. 화자를 쓰는 종류면 목록의 첫 화자를 넣습니다(목록이 비면 화자 없음). */
        [[nodiscard]] static DialogueAssetNode makeNewNode( const DialogueGraphAsset& graph, DialogueAssetNodeType type, uint32 nodeID );

        /** @brief 노드 본문 미리보기에 그대로 보이는 최대 바이트 수입니다. 넘으면 `kBodyPreviewCutBytes` 앞에서 자르고 "..." 를 붙인다. */
        static constexpr size_t kBodyPreviewMaxBytes = 40;
        static constexpr size_t kBodyPreviewCutBytes = 37;
        /**
         * @brief 노드 본문 @p text 의 미리보기에 보일 앞부분 길이(바이트)입니다. @p text 길이보다 짧으면 잘린 것이다.
         * @details 자르는 자리는 UTF-8 글자 경계로 물린다(`StringUtil::floorToUTF8Boundary`). 바이트 자리에서 자르면 한글 대사가 글자 한가운데서 끊겨 깨진 글이 그려졌다.
         */
        [[nodiscard]] static size_t computeBodyPreviewLength( string_view text );

    private:
        expected<ReadResult, string> readDocument( string_view path, DialogueGraphAsset& outStaged, string& outStatus ) const override;
        [[nodiscard]] bool           readSnapshot( string_view text, DialogueGraphAsset& outGraph ) const override;
        void                         fillDefaultNodes( DialogueGraphAsset& inoutGraph ) const override { makeDefaultGraph( inoutGraph ); }
        [[nodiscard]] LinkEnds       getLinkEnds( const DialogueAssetLink& link ) const override { return LinkEnds{ DialogueGraphAsset::decodePinNodeID( link._fromPin ), DialogueGraphAsset::decodePinNodeID( link._toPin ) }; }
        /** @brief 핀 오프셋(어느 출력 · 선택지인지)은 그대로 두고 노드만 바꿉니다. */
        void setLinkEnds( DialogueAssetLink& inoutLink, const LinkEnds& ends ) const override;
    };
} // namespace sw::editor
