/**
 * @file AnimationGraphEditModel.h
 * @brief 애니메이션 그래프 창의 편집 모델 — 그래프 사본, 읽기 · 쓰기, 상태 · 전이 · 파라미터 편집 명령입니다. ImGui 를 모릅니다.
 * @details 고름 · 놓기 · 주석 · 복사와 되돌리기 글은 기반(`EditorGraphAssetEditModel`)이 든다. 창(`AnimationGraphPanel`)은 커맨드 헤더(`EditorToolAssetCommands`)를 보지 않고 여기를 지난다(MVVM 계약).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimationPoseNodeType;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;

    /**
     * @class AnimationGraphEditModel
     * @brief 애니메이션 그래프 창의 편집 모델입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class AnimationGraphEditModel final : public EditorGraphAssetEditModel<AnimationGraphAsset>
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 새 상태의 이름입니다(유니티 Animator 의 New State 자리). 상태 이름이 곧 클립이라 실제 클립 이름을 지어내지 않고, 인스펙터에서 고쳐 쓴다. */
        static constexpr const utf8* kNewStateName = "State";
        /** @brief 노드 더하기 메뉴에서 클립 상태의 번호입니다. 포즈 노드 종류는 이 뒤에 등록 순서로 붙는다. */
        static constexpr uint32 kClipStateTypeID = 0;

        // ------------------------------------------------------------------------------
        // 캔버스 편집: 창이 든 사본을 고치고 그리기 끝의 `publishEdit` 가 알린다
        // ------------------------------------------------------------------------------
        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override;
        /** @brief 노드의 들어오는 핀 · 나가는 핀 id 입니다. */
        [[nodiscard]] static constexpr uint32 makeInputPinID( uint32 nodeID ) { return kPinCode.encode( nodeID, kInputPinSlot ); }
        [[nodiscard]] static constexpr uint32 makeOutputPinID( uint32 nodeID ) { return kPinCode.encode( nodeID, kOutputPinSlot ); }
        /** @brief 핀 id 를 풉니다. 이 그래프의 핀이 아니면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, bool& outbInput ) const;
        /** @brief 나가는 핀 @p fromPin 의 상태에서 들어오는 핀 @p toPin 의 상태로 전이를 더합니다. */
        void connectPins( uint32 fromPin, uint32 toPin );
        /** @brief 상태 @p fromNodeID 에서 @p toNodeID 로 전이를 더하고 그 전이를 고릅니다. */
        void connectNodes( uint32 fromNodeID, uint32 toNodeID );
        /** @brief 노드 더하기 메뉴(도구줄 · 캔버스)의 항목입니다 — 클립 상태와 등록된 포즈 노드 종류(`AnimationPoseNodeRegistry`). 이름 포인터는 다음 호출까지 모델이 든다. */
        void collectNodeTypes( vector<EditorGraphNodeType>& outListType );
        /**
         * @brief 메뉴 항목 @p typeID(`collectNodeTypes` 의 번호)의 상태를 더하고 고릅니다. @p canvasPosition 이 비면 노드 수만큼 비켜 계단처럼 놓는다.
         * @details 포즈 노드의 정의는 종류의 첫 값(`AnimationPoseNodeType::makeDefaultNodeDef`)이고, 그 값이 쓰는 파라미터를 선언에 더해 저장 · 되돌리기 글이 계약을 지킨다.
         * @return 모르는 종류면 더하지 않고 false 입니다.
         */
        bool addNode( uint32 typeID, const optional<float2>& canvasPosition );

        /** @brief 그래프를 @p path 에 씁니다. 실패하면 커맨드가 오류를 남기고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, string_view path ) const;

        // ------------------------------------------------------------------------------
        // 편집 명령: 고친 뒤 이 명령이 정한 되돌리기 이름으로 @p recorder 에 알린다(감사 E-16, 창은 알림 · 이름을 모른다)
        // ------------------------------------------------------------------------------
        /** @brief 레이어 편집(`AnimationGraphLayerEditModel` — 이름은 그 모델이 정했다)을 알립니다. */
        static void commitLayerEdit( const DocumentEditRecorder& recorder, const utf8* pLayerEditLabel );
        /**
         * @brief @p inoutGraph 의 상태 이름 @p inoutStateName 을 @p name 으로 바꾸고 "Rename Animation State" 로 알립니다. 진입 노드였으면 `entry` 도 따라간다.
         * @details 이름은 상태를 찾는 열쇠다(`AnimationGraphAsset::findNodeByName` 은 첫 일치를 준다). 비었거나 그대로거나 다른 상태가 쓰는 이름이면 바꾸지 않고 false 입니다.
         */
        [[nodiscard]] static bool renameState( AnimationGraphAsset& inoutGraph, string& inoutStateName, const DocumentEditRecorder& recorder, string_view name );
        /**
         * @brief 앞 상태와 이름이 겹치는 상태에 처음 비는 번호를 붙입니다(`Idle` → `Idle2`). 먼저 있던 상태가 이름을 지킨다.
         * @details 노드를 더하거나 붙여 넣거나 복제한 뒤(`applyNodeRules`) 지난다. 겹친 이름은 `findNodeByName` 이 첫 상태만 찾아 진입 · 전이가 엉뚱한 상태로 간다.
         */
        static void fitStateNames( AnimationGraphAsset& inoutGraph );
        /**
         * @brief 노드를 더하거나 뺀 뒤 진입 노드(`entry`)가 있는 노드를 가리키게 맞춥니다. 노드가 없으면 비우고, 가리키던 노드가 없으면 첫 노드로 적습니다.
         * @details 빈 그래프에 처음 더한 노드, 진입 노드를 지운 뒤, 복사 조각이 여기를 지난다. 저장 · 되돌리기 글이 진입 검사(`AnimationGraphAsset::validateEntryNode`)를 지나게 한다.
         */
        static void fitEntryNode( AnimationGraphAsset& inoutGraph );
        /** @brief 노드가 없는 그래프에 진입 상태 하나(`kNewStateName`)를 넣습니다. 노드가 있으면 그대로 둡니다. */
        static void ensureDefaultState( AnimationGraphAsset& inoutGraph );
        /**
         * @brief 상태 @p stateName 을 그래프의 진입 노드(`entry`)로 정하고 "Set Entry Animation State" 로 알립니다(유니티 Animator 의 Set as Layer Default State).
         * @details 그래프에 없는 이름이거나 이미 진입 노드면 아무것도 하지 않고 false 입니다 — 저장한 글이 진입 검사를 지나는 값만 들인다.
         */
        static bool setEntryNode( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, string_view stateName );
        /** @brief 상태의 반복(비면 클립을 따른다)을 정하고 "Edit Animation State" 로 알립니다. */
        static void setStateLoopMode( optional<LoopMode>& inoutLoopMode, const DocumentEditRecorder& recorder, const optional<LoopMode>& loopMode );
        /** @brief 포즈 노드 칸을 @p edited 로 바꾸고 "Edit Animation Pose Node" 로 알립니다(계약 검사는 부른 쪽이 먼저 했다). */
        static void setPoseNode( AnimationGraphPoseNodeDef& inoutPoseNode, const DocumentEditRecorder& recorder, AnimationGraphPoseNodeDef&& edited );
        /** @brief 몽타주 섹션 목록 @p listSection 에 더할 새 섹션 이름("Section<개수 + 1>" 부터 겹치지 않는 번호)입니다. */
        [[nodiscard]] static hashed_string makeNewSectionName( const vector<AnimationMontageSection>& listSection );
        /** @brief 전이 칸(조건 · 블렌드)을 다 고쳤습니다 — "Edit Animation Transition". */
        static void commitTransitionEdit( const DocumentEditRecorder& recorder );

        // 파라미터 목록(유니티 Animator 의 Parameters 탭 · 언리얼 AnimBP 변수 목록). 저장한 글이 로드의 선언 대조(`AnimationGraphAsset::validateParameterUses`)를 지나는 편집만 들인다.
        /** @brief 종류 @p type 의 파라미터를 겹치지 않는 이름("NewFloat", "NewFloat2" …)으로 더하고 "Add Animation Parameter" 로 알립니다. */
        static void addParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, AnimationParameterType type );
        /** @brief 파라미터 @p name 을 @p newName 으로 바꾸고 그 이름을 쓰는 칸도 함께 바꿉니다("Rename Animation Parameter"). 새 이름이 비었거나 이미 있으면 경고만 남깁니다. */
        static void renameParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, const hashed_string& newName );
        /** @brief 파라미터의 종류를 바꾸고 기본값을 0 으로 되돌립니다("Edit Animation Parameter"). 쓰는 칸이 새 종류를 받지 않으면 경고만 남깁니다. */
        static void setParameterType( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, AnimationParameterType type );
        /** @brief 기본값을 정합니다("Edit Animation Parameter"). 불은 0 · 1 로 맞추고, 트리거는 꺼진 채 시작해야 해서 바꾸지 않습니다. */
        static void setParameterDefault( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name, float32 value );
        /** @brief 파라미터를 지웁니다("Remove Animation Parameter"). 쓰는 칸이 있으면 지우지 않고 경고만 남깁니다(유니티는 그 조건을 함께 지우지만, 여기서는 칸을 먼저 다른 이름으로 고르게 한다). */
        static void removeParameter( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const hashed_string& name );
        /** @brief 이름마다 쓰는 칸 수를 한 번 훑어 @p outMapCount 에 채웁니다(비어 있는 이름은 세지 않는다). 파라미터 줄마다 `countParameterUses` 로 그래프를 다시 훑지 않는 표 그리기용입니다. */
        static void collectParameterUseCounts( const AnimationGraphAsset& graph, unordered_map<hashed_string, uint32>& outMapCount );
        /** @brief 선언에 없거나 종류가 맞지 않는 이름을 쓰는 칸 수입니다. 0 이 아니면 저장한 글이 로드 오류다. */
        [[nodiscard]] static uint32 countUndeclaredParameterUses( const AnimationGraphAsset& graph );
        /**
         * @brief 칸 @p inoutName 이 @p type 나 @p otherType 의 선언을 가리키게 맞춥니다. 이미 맞으면 그대로, 아니면 그 종류의 첫 선언, 없으면 그 종류로 새로 선언합니다.
         * @details 전이의 비교를 트리거로(또는 반대로) 바꿀 때 부른다. 알림은 부른 쪽의 편집 명령이 한다.
         */
        static void fitParameter( AnimationGraphAsset& inoutGraph, hashed_string& inoutName, AnimationParameterType type, AnimationParameterType otherType );

        /** @brief 포즈 노드 종류 @p typeName 의 계약입니다(`AnimationPoseNodeRegistry`). 모르는 종류면 nullptr 입니다. */
        [[nodiscard]] static const AnimationPoseNodeType* findPoseNodeType( const hashed_string& typeName );

    private:
        /** @brief 이름 @p name 을 쓰는 칸 수입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint32 countParameterUses( const AnimationGraphAsset& graph, const hashed_string& name );

    private:
        expected<ReadResult, string> readDocument( string_view path, AnimationGraphAsset& outStaged, string& outStatus ) const override;
        /** @brief 이 애셋의 읽기는 이름 대조를 빼고 읽는 길이 없다. 편집 명령과 `applyNodeRules` 가 모든 중간 상태를 읽히는 글로 지킨다. */
        [[nodiscard]] bool     readSnapshot( string_view text, AnimationGraphAsset& outGraph ) const override { return outGraph.loadFromDetachedText( text ); }
        void                   fillDefaultNodes( AnimationGraphAsset& inoutGraph ) const override { ensureDefaultState( inoutGraph ); }
        void                   applyNodeRules( AnimationGraphAsset& inoutGraph ) const override;
        [[nodiscard]] LinkEnds getLinkEnds( const AnimationStateTransition& link ) const override { return LinkEnds{ link._fromNode, link._toNode }; }
        void                   setLinkEnds( AnimationStateTransition& inoutLink, const LinkEnds& ends ) const override;
        /** @brief 되돌리기 글은 펼친 그래프라 부모를 적지 않는다. 문서의 부모를 지켜 저장이 계속 차이만 쓰게 한다. */
        void keepBaseID( AnimationGraphAsset& inoutRestored ) const override { inoutRestored._baseID = _graph._baseID; }
        /** @brief 전이를 더하고 그 id 를 돌려줍니다. */
        uint32 appendLink( uint32 fromNodeID, uint32 toNodeID );

        static constexpr EditorGraphPinCode kPinCode{ 10 };
        static constexpr uint32             kInputPinSlot  = 1;
        static constexpr uint32             kOutputPinSlot = 2;

    private:
        vector<hashed_string> _listPoseTypeName{}; ///< 노드 더하기 메뉴의 포즈 노드 종류(`collectNodeTypes` 가 채운다)
    };
} // namespace sw::editor
