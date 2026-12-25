/**
 * @file SkillTreeComponent.h
 * @brief 조작 캐릭터의 스킬 트리 화면을 여는 클라이언트 컴포넌트입니다. 랭크 규칙은 같은 오브젝트의 `CharacterGrowthComponent` 가 판정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SkillTreeComponent
     * @brief 트리의 스킬마다 올리기 줄과(랭크가 있으면) 내리기 줄을 보입니다. 올릴 수 없는 줄은 까닭(`SkillResult`)을 적고 끕니다.
     * @details 진화 분기 · 되돌리기 줄은 프리셋 줄 뒤에 붙습니다. 분기를 고르는 것이 확인이고 화면을 닫으면 취소입니다.
     */
    REFLECT( Category = "UI", DisplayName = "Skill Tree", Tooltip = "Opens the skill tree screen of the character on this object" )
    class SW_GAME_API SkillTreeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SkillTreeComponent );

        static constexpr int32 kRankUp          = 1;
        static constexpr int32 kRankDown        = 2;
        static constexpr int32 kReset           = 3;
        static constexpr int32 kSavePreset      = 4;
        static constexpr int32 kLoadPreset      = 5;
        static constexpr int32 kPresetSlotCount = 2;
        static constexpr int32 kEvolve          = 6;
        static constexpr int32 kDevolve         = 7;

        explicit SkillTreeComponent( GameObject& owner );
        ~SkillTreeComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onEndPlay() override;

        /** @brief 스킬 트리 화면을 엽니다. 이미 열렸거나 성장 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openSkillTree();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickSkillRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. 첫 줄은 남은 점수입니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "SkillTree.Open", Tooltip = "Whether the skill tree screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        void handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "UI", DisplayName = "Open Button", Tooltip = "Pawn button that opens the skill tree (empty: opened by code only)" )
        hashed_string _openButton{};
        PROPERTY( Transient )
        optional<int32> _openIndex;
        PROPERTY( Transient )
        UIOwnedScreen _screen;
    };
} // namespace sw
