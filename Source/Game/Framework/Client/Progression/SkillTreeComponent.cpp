#include "pch.h"

#include "Game/Framework/Client/Progression/SkillTreeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/CharacterGrowthComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeFqn.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SkillTreeComponentInternal
        {
            /** @brief 올릴 수 있는 랭크 하나의 미리보기(능력치 · 어빌리티 레벨)를 덧붙입니다. */
            static void appendPreview( StringBuilder<constant::buffer::kMax256>& inoutBuilder, const SkillDef& skill, int32 rank )
            {
                for ( const StatValue& stat : skill._statsPerRank.getValues() )
                {
                    inoutBuilder.appendFormat( "   %# %#%#", stat._name.c_str(), stat._value >= 0.0f ? "+" : "-", MathUtil::abs( stat._value ) );
                }
                if ( skill._ability.empty() == false )
                    inoutBuilder.appendFormat( "   %# Lv%#>%#", skill._ability.c_str(), rank, rank + 1 );
            }

            /** @brief 선행 깊이만큼 들여 쓰고 선행이 있으면 연결선을 긋습니다. */
            static void appendConnector( StringBuilder<constant::buffer::kMax256>& inoutBuilder, const SkillTreeDef& tree, const SkillDef& skill )
            {
                const int32 depth = tree.computeDepth( skill._id );
                for ( int32 level = 1; level < depth; ++level )
                {
                    inoutBuilder.append( "   " );
                }
                if ( depth > 0 )
                    inoutBuilder.append( "└─ " );
            }
        };
    } // namespace

    SkillTreeComponent::SkillTreeComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( false );
    }

    SkillTreeComponent::~SkillTreeComponent() = default;

    void SkillTreeComponent::onEndPlay()
    {
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool SkillTreeComponent::openSkillTree()
    {
        UISubsystem* const pUI      = game::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<CharacterGrowthComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource source = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &SkillTreeComponent::buildRows, this );
        const RowPanelScreen::RowAction action = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &SkillTreeComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void SkillTreeComponent::buildRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        if ( pGrowth == nullptr )
            return;

        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "points %#   level %#", pGrowth->getSkillPoints(), pGrowth->getLevel() );
        outListRow.push_back( PanelRow{ string( builder.view() ) } );
        const int32 treeCount = pGrowth->getSkillTreeCount();
        for ( int32 treeIndex = 0; treeIndex < treeCount; ++treeIndex )
        {
            const optional<SkillTreeState> state = pGrowth->makeSkillState( pGrowth->getState(), treeIndex );
            if ( state.has_value() == false )
                continue;
            const SkillTreeDef& tree = *state->getTree();
            if ( treeCount > 1 )
                outListRow.push_back( PanelRow{ string( tree._id.c_str() ) } );
            for ( const SkillDef& skill : tree._listSkill )
            {
                const int32       rank   = state->getRank( skill._id );
                const SkillResult result = state->evaluateRankUp( skill._id, pGrowth->getLevel() );
                builder.clear();
                SkillTreeComponentInternal::appendConnector( builder, tree, skill );
                builder.appendFormat( "%#   %#/%#   cost %#", skill._id.c_str(), rank, skill._maxRank, skill._cost );
                if ( result == SkillResult::Ok )
                    SkillTreeComponentInternal::appendPreview( builder, skill, rank );
                else
                    builder.appendFormat( "   [%#]", getEnumName( result ) );
                if ( result == SkillResult::RequirementMissing )
                {
                    for ( const SkillRequirement& requirement : skill._listRequirement )
                    {
                        if ( state->getRank( requirement._skillID ) < requirement._rank )
                            builder.appendFormat( " %#:%#", requirement._skillID.c_str(), requirement._rank );
                    }
                }
                outListRow.push_back( PanelRow{ string( builder.view() ), skill._id, kRankUp, 0, result == SkillResult::Ok } );
                if ( rank == 0 || tree._resetCost > 0 ) // 되돌리기에 값을 받는 트리는 한 랭크씩 거저 내리지 못한다
                    continue;
                builder.clear();
                builder.appendFormat( "    %#  -1", skill._id.c_str() );
                outListRow.push_back( PanelRow{ string( builder.view() ), skill._id, kRankDown } );
            }
            builder.clear();
            builder.appendFormat( "Reset %#   cost %#", tree._id.c_str(), tree._resetCost );
            outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, kReset, treeIndex, state->getSpentPoints() > 0 } );
        }
        for ( int32 slot = 0; slot < kPresetSlotCount; ++slot )
        {
            const bool bSaved = VectorUtil::containsBy<&GrowthSkillPreset::_slot>( pGrowth->getState()._listSkillPreset, slot );
            builder.clear();
            builder.appendFormat( "Save preset %#", slot + 1 );
            outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, kSavePreset, slot, pGrowth->getState()._listSkillRank.empty() == false } );
            builder.clear();
            builder.appendFormat( "Load preset %#", slot + 1 );
            outListRow.push_back( PanelRow{ string( builder.view() ), hashed_string{}, kLoadPreset, slot, bSaved } );
        }
    }

    bool SkillTreeComponent::pickSkillRow( int32 row )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        vector<PanelRow>                listRow;
        buildRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pGrowth == nullptr || bInRange == false )
            return false;
        const PanelRow& panelRow = listRow[static_cast<size_t>( row )];
        if ( panelRow._bEnabled == false )
            return false;
        if ( panelRow._verb == kRankUp )
            return pGrowth->rankUpSkill( panelRow._id ) == SkillResult::Ok;
        if ( panelRow._verb == kRankDown )
            return pGrowth->rankDownSkill( panelRow._id ) == SkillResult::Ok;
        if ( panelRow._verb == kReset )
            return pGrowth->resetSkills( panelRow._argument );
        if ( panelRow._verb == kSavePreset )
            return pGrowth->saveSkillPreset( panelRow._argument );
        if ( panelRow._verb == kLoadPreset )
            return pGrowth->applySkillPreset( panelRow._argument );
        return false;
    }

    void SkillTreeComponent::handleRow( int32 row )
    {
        (void)pickSkillRow( row ); // 거절된 까닭은 다시 만든 줄이 보여 준다
    }
} // namespace sw
