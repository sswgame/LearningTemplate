#include "pch.h"

#include "Game/Framework/Client/Progression/SkillTreeComponent.h"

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
        const SkillTreeDef* const      pTree = pGrowth->acquireSkillTree();
        const optional<SkillTreeState> state = pGrowth->makeSkillState( pGrowth->getState() );
        if ( pTree == nullptr || state.has_value() == false )
            return;

        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#   points %#   level %#", pTree->_id.c_str(), pGrowth->getSkillPoints(), pGrowth->getLevel() );
        outListRow.push_back( PanelRow{ string( builder.view() ) } );
        for ( const SkillDef& skill : pTree->_listSkill )
        {
            const int32       rank   = state->getRank( skill._id );
            const SkillResult result = state->evaluateRankUp( skill._id, pGrowth->getLevel() );
            builder.clear();
            builder.appendFormat( "%#   %#/%#   cost %#", skill._id.c_str(), rank, skill._maxRank, skill._cost );
            if ( result != SkillResult::Ok )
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
            if ( rank == 0 )
                continue;
            builder.clear();
            builder.appendFormat( "    %#  -1", skill._id.c_str() );
            outListRow.push_back( PanelRow{ string( builder.view() ), skill._id, kRankDown } );
        }
        outListRow.push_back( PanelRow{ string( "Reset all" ), hashed_string{}, kReset, 0, state->getSpentPoints() > 0 } );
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
            return pGrowth->resetSkills();
        return false;
    }

    void SkillTreeComponent::handleRow( int32 row )
    {
        (void)pickSkillRow( row ); // 거절된 까닭은 다시 만든 줄이 보여 준다
    }
} // namespace sw
