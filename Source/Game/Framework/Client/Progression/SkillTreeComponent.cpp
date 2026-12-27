#include "pch.h"

#include "Game/Framework/Client/Progression/SkillTreeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SkillTreeComponentInternal
        {
            /** @brief 줄 하나입니다. @p pCommand 는 누르면 부를 `SkillTreeComponent` 의 줄 명령 함수 이름입니다. */
            static PanelRow makeRow( string_view label, const hashed_string& id, const utf8* pCommand, int32 argument = 0, bool bEnabled = true )
            {
                return PanelRow{ string( label ), id, hashed_string( pCommand ), argument, bEnabled };
            }

            /** @brief 올릴 수 있는 랭크 하나의 미리보기(능력치 · 어빌리티 레벨)를 덧붙입니다. */
            static void appendPreview( StringBuilder<constant::buffer::kMax256>& inoutBuilder, const SkillDef& skill, const hashed_string& abilityID, int32 rank )
            {
                for ( const StatValue& stat : skill._statsPerRank.getValues() )
                {
                    inoutBuilder.appendFormat( "   %# %#%#", stat._name.c_str(), stat._value >= 0.0f ? "+" : "-", MathUtil::abs( stat._value ) );
                }
                if ( abilityID.empty() == false )
                    inoutBuilder.appendFormat( "   %# Lv%#>%#", abilityID.c_str(), rank, rank + 1 );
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
        , _openIndex{}
        , _screen{}
    {
        setCanEverTick( false );
    }

    SkillTreeComponent::~SkillTreeComponent() = default;

    void SkillTreeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _openIndex = PawnComponent::findOwnerButton( *this, _openButton );
        setCanEverTick( _openIndex.has_value() );
    }

    void SkillTreeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _openIndex ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( SkillTreeComponent& self, GameObjectManager& )
        { (void)self.openSkillTree(); } ); // 이미 열려 있으면 아무 일도 없다
    }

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
        const RowPanelScreen::FillRowsDelegate   source = SW_DELEGATE_METHOD( RowPanelScreen::FillRowsDelegate, &SkillTreeComponent::populateRows, this );
        const RowPanelScreen::RowClickedDelegate action = SW_DELEGATE_METHOD( RowPanelScreen::RowClickedDelegate, &SkillTreeComponent::handleRow, this );

        _screen = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action ) );
        return _screen.isHeld();
    }

    void SkillTreeComponent::populateRows( vector<PanelRow>& outListRow )
    {
        outListRow.clear();
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        if ( pGrowth == nullptr )
            return;

        StringBuilder<constant::buffer::kMax256> builder;
        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 스킬 · 트리 · 능력치는 데이터의 id 그대로다.
        outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "SkillTree", "Summary" ).addInteger( "points", pGrowth->getSkillPoints() ).addInteger( "level", pGrowth->getLevel() ).str() } );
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
                // 연결선 · 미리보기 · 모자란 선행(기호와 id)은 글 그대로 메시지의 앞뒤 인자로 싣는다
                builder.clear();
                SkillTreeComponentInternal::appendConnector( builder, tree, skill );
                LocalizedMessage label = result == SkillResult::Ok ? SW_LOCALIZED_MESSAGE( "SkillTree", "Skill" ) : SW_LOCALIZED_MESSAGE( "SkillTree", "SkillRefused" );
                label.addText( "indent", builder.view() ).addText( "skill", skill._id.c_str() ).addInteger( "rank", rank ).addInteger( "max", skill._maxRank ).addInteger( "cost", skill._cost );
                builder.clear();
                if ( result == SkillResult::Ok )
                    SkillTreeComponentInternal::appendPreview( builder, skill, SkillForm::findAbility( pGrowth->getState()._listSkillForm, skill ), rank );
                else
                    label.addKey( "reason", LocalizedText::makeEnumKey( result ) );
                if ( result == SkillResult::RequirementMissing )
                {
                    for ( const SkillRequirement& requirement : skill._listRequirement )
                    {
                        if ( state->getRank( requirement._skillID ) < requirement._rank )
                            builder.appendFormat( " %#:%#", requirement._skillID.c_str(), requirement._rank );
                    }
                }
                outListRow.push_back( PanelRow{ label.addText( "detail", builder.view() ).str(), skill._id, hashed_string( "rankUp" ), 0, result == SkillResult::Ok } );
                if ( rank == 0 || tree._resetCost > 0 ) // 되돌리기에 값을 받는 트리는 한 랭크씩 거저 내리지 못한다
                    continue;
                builder.clear();
                builder.appendFormat( "    %#  -1", skill._id.c_str() );
                outListRow.push_back( SkillTreeComponentInternal::makeRow( builder.view(), skill._id, "rankDown" ) );
            }
            const string reset = SW_LOCALIZED_MESSAGE( "SkillTree", "Reset" ).addText( "tree", tree._id.c_str() ).addInteger( "cost", tree._resetCost ).str();
            outListRow.push_back( PanelRow{ reset, hashed_string{}, hashed_string( "resetTree" ), treeIndex, state->getSpentPoints() > 0 } );
        }
        for ( int32 slot = 0; slot < kPresetSlotCount; ++slot )
        {
            const bool   bSaved = VectorUtil::containsBy<&GrowthSkillPreset::_slot>( pGrowth->getState()._listSkillPreset, slot );
            const string save   = SW_LOCALIZED_MESSAGE( "SkillTree", "SavePreset" ).addInteger( "slot", slot + 1 ).str();
            outListRow.push_back( PanelRow{ save, hashed_string{}, hashed_string( "savePreset" ), slot, pGrowth->getState()._listSkillRank.empty() == false } );
            outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "SkillTree", "LoadPreset" ).addInteger( "slot", slot + 1 ).str(), hashed_string{}, hashed_string( "loadPreset" ), slot, bSaved } );
        }
        vector<hashed_string> listMet;
        for ( int32 treeIndex = 0; treeIndex < treeCount; ++treeIndex )
        {
            const SkillTreeDef* const pTree = pGrowth->acquireSkillTreeDef( treeIndex );
            if ( pTree == nullptr )
                continue;
            for ( const SkillDef& skill : pTree->_listSkill )
            {
                if ( skill._listEvolution.empty() || pGrowth->findSkillRank( skill._id ) == 0 )
                    continue;
                if ( pGrowth->canDevolveSkill( skill._id ) )
                {
                    const string revert = SW_LOCALIZED_MESSAGE( "SkillTree", "Revert" ).addText( "skill", skill._id.c_str() ).addText( "form", SkillForm::findAbility( pGrowth->getState()._listSkillForm, skill ).c_str() ).str();
                    outListRow.push_back( PanelRow{ revert, skill._id, hashed_string( "devolve" ) } );
                    continue;
                }
                if ( VectorUtil::containsBy<&SkillForm::_skillID>( pGrowth->getState()._listSkillForm, skill._id ) )
                    continue;
                pGrowth->collectSkillEvolveTargets( skill._id, listMet );
                for ( int32 branch = 0; branch < static_cast<int32>( skill._listEvolution.size() ); ++branch )
                {
                    const hashed_string& targetID = skill._listEvolution[static_cast<size_t>( branch )]._targetID;
                    builder.clear();
                    builder.appendFormat( "%# > %#", skill._id.c_str(), targetID.c_str() );
                    outListRow.push_back( SkillTreeComponentInternal::makeRow( builder.view(), skill._id, "evolve", branch, VectorUtil::contains( listMet, targetID ) ) );
                }
            }
        }
    }

    bool SkillTreeComponent::pickSkillRow( int32 row )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        vector<PanelRow>                listRow;
        populateRows( listRow );
        const bool bInRange = 0 <= row && row < static_cast<int32>( listRow.size() );
        if ( pGrowth == nullptr || bInRange == false )
            return false;
        const PanelRow& panelRow = listRow[static_cast<size_t>( row )];
        if ( panelRow._bEnabled == false )
            return false;
        return panelRow._command.empty() == false && RowPanelScreen::runCommand( *this, panelRow._command, panelRow._id, panelRow._argument );
    }

    bool SkillTreeComponent::rankUp( const hashed_string& id, int32 /*argument*/ )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->rankUpSkill( id ) == SkillResult::Ok;
    }

    bool SkillTreeComponent::rankDown( const hashed_string& id, int32 /*argument*/ )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->rankDownSkill( id ) == SkillResult::Ok;
    }

    bool SkillTreeComponent::resetTree( const hashed_string& /*id*/, int32 argument )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->resetSkills( argument );
    }

    bool SkillTreeComponent::savePreset( const hashed_string& /*id*/, int32 argument )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->saveSkillPreset( argument );
    }

    bool SkillTreeComponent::loadPreset( const hashed_string& /*id*/, int32 argument )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->applySkillPreset( argument );
    }

    bool SkillTreeComponent::evolve( const hashed_string& id, int32 argument )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        const SkillDef* const           pSkill  = pGrowth != nullptr ? pGrowth->acquireSkillDef( id ) : nullptr;
        const bool                      bBranch = pSkill != nullptr && VectorUtil::isValidIndex( pSkill->_listEvolution, argument );
        return bBranch && pGrowth->evolveSkill( id, pSkill->_listEvolution[static_cast<size_t>( argument )]._targetID );
    }

    bool SkillTreeComponent::devolve( const hashed_string& id, int32 /*argument*/ )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->devolveSkill( id );
    }

    void SkillTreeComponent::handleRow( int32 row )
    {
        (void)pickSkillRow( row ); // 거절된 까닭은 다시 만든 줄이 보여 준다
    }
} // namespace sw
