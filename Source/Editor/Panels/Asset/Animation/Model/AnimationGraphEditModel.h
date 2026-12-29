/**
 * @file AnimationGraphEditModel.h
 * @brief 애니메이션 그래프 문서를 읽고 쓰는 명령입니다. ImGui 없이 그래프 값만 다룹니다.
 * @details 창(`AnimationGraphPanel`)이 커맨드 헤더(`EditorToolAssetCommands`)를 보지 않게 여기를 지난다 — 대화 그래프의 `DialogueGraphEditModel` 와 같은 자리다(MVVM 계약).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class LoopMode : uint8;
    enum class AnimationParameterType : uint8;

    class AnimationGraphAsset;
    struct AnimationStateTransition;
    struct AnimationGraphPoseNodeDef;
    struct AnimationMontageSection;
    struct AnimationPoseNodeType;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;

    /**
     * @struct AnimationGraphEditModel
     * @brief 애니메이션 그래프 문서 명령 묶음입니다.
     */
    REFLECT( DevReflect )
    struct AnimationGraphEditModel
    {
        REFLECT_BODY( DevReflect );
        /** @brief 새 상태의 이름입니다(유니티 Animator 의 New State 자리). 상태 이름이 곧 클립이라 실제 클립 이름을 지어내지 않고, 인스펙터에서 고쳐 쓴다. */
        static constexpr const utf8* kNewStateName = "State";

        // ------------------------------------------------------------------------------
        // 편집 명령: 고친 뒤 이 명령이 정한 되돌리기 이름으로 @p recorder 에 알린다(감사 E-16, 창은 알림 · 이름을 모른다)
        // ------------------------------------------------------------------------------
        /** @brief 레이어 편집(`AnimationGraphLayerEditModel` — 이름은 그 모델이 정했다)을 알립니다. */
        static void commitLayerEdit( const DocumentEditRecorder& recorder, const utf8* pLayerEditLabel );
        /** @brief 창이 노드를 하나 더했습니다 — "Add Animation Graph Node". */
        static void commitNodeAdded( const DocumentEditRecorder& recorder );
        /** @brief 링크 @p link 를 더하고 "Link Animation Graph Nodes" 로 알립니다. */
        static void addLink( AnimationGraphAsset& inoutGraph, const DocumentEditRecorder& recorder, const AnimationStateTransition& link );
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
        /** @brief Resource 상대 경로 @p path 의 애니메이션 그래프 문서를 읽습니다(`EditorToolAssetCommands::loadToolDocument`). */
        static ReadResult loadGraph( AnimationGraphAsset& outGraph, string_view path );
        /** @brief 애니메이션 그래프 문서를 @p path 에 씁니다. 실패하면 커맨드가 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool saveGraph( AssetWriter& writer, const AnimationGraphAsset& graph, string_view path );

        // 포즈 노드 종류 표(`AnimationPoseNodeRegistrySubsystem` — 엔진 서비스)를 읽는 창구다. 패널 뷰는 서비스를 찾지 않는다(EditorLayers.toml).
        /** @brief 등록된 포즈 노드 종류 이름들입니다. 게임 · 플러그인이 더할 수 있어 메뉴를 열 때마다 다시 읽는다. */
        [[nodiscard]] static vector<hashed_string> getPoseNodeTypeNames();
        /** @brief 종류 @p typeName 의 기본 정의를 @p outDef 에 채웁니다. 모르는 종류면 표가 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool tryMakeDefaultPoseNode( const hashed_string& typeName, AnimationGraphPoseNodeDef& outDef );
        /** @brief 종류 @p typeName 의 계약입니다. 모르는 종류면 nullptr 입니다. */
        [[nodiscard]] static const AnimationPoseNodeType* findPoseNodeType( const hashed_string& typeName );

    private:
        /** @brief 이름 @p name 을 쓰는 칸 수입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static uint32 countParameterUses( const AnimationGraphAsset& graph, const hashed_string& name );
    };
} // namespace sw::editor
