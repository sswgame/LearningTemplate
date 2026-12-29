/**
 * @file SkillTreeComponent.cpp
 * @brief 조작 캐릭터의 스킬 트리 화면을 여는 클라이언트 컴포넌트입니다. 랭크 규칙은 같은 오브젝트의 `CharacterGrowthComponent` 가 판정합니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /**
     * @class SkillTreeComponent
     * @brief 트리의 스킬마다 올리기 줄과(랭크가 있으면) 내리기 줄을 보입니다. 올릴 수 없는 줄은 까닭(`SkillResult`)을 적고 끕니다.
     * @details 진화 분기 · 되돌리기 줄은 프리셋 줄 뒤에 붙습니다. 분기를 고르는 것이 확인이고 화면을 닫으면 취소입니다.
     */
    REFLECT( Category = "UI", DisplayName = "Skill Tree", Tooltip = "Opens the skill tree screen of the character on this object" )
    class SkillTreeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SkillTreeComponent );

        static constexpr int32 kPresetSlotCount = 2;

        explicit SkillTreeComponent( GameObject& owner );
        ~SkillTreeComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onEndPlay() override;

        /** @brief 스킬 트리 화면을 엽니다. 이미 열렸거나 성장 컴포넌트가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool openSkillTree();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickSkillRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. 첫 줄은 남은 점수입니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "SkillTree.Open", Tooltip = "Whether the skill tree screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

        // 줄 명령이다. 줄(`PanelRow::_command`)이 함수 이름으로 부른다(`RowPanelScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더하고 줄이 그 이름을 싣는다.
        // @p id 는 스킬 id, @p argument 는 트리 · 프리셋 칸 · 진화 갈래 번호다. 규칙이 거절하면 false 다.
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Raise the skill id by one rank" )
        bool rankUp( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Lower the skill id by one rank" )
        bool rankDown( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Reset the skill tree of index argument" )
        bool resetTree( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Save the skill ranks to the preset slot argument" )
        bool savePreset( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Apply the preset slot argument" )
        bool loadPreset( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Evolve the skill id along the branch of index argument" )
        bool evolve( const hashed_string& id, int32 argument );
        FUNCTION( Category = "Skill Tree Row", Tooltip = "Revert the evolved skill id" )
        bool devolve( const hashed_string& id, int32 argument );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "UI", DisplayName = "Open Button", Tooltip = "Pawn button that opens the skill tree (empty: opened by code only)" )
        hashed_string _openButton{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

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
        , _screen{}
    {
        setCanEverTick( false );
    }

    SkillTreeComponent::~SkillTreeComponent() = default;

    void SkillTreeComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        setCanEverTick( PawnComponent::findOwnerButton( *this, _openButton ).has_value() );
    }

    void SkillTreeComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasNamedButtonTriggered( _openButton ) == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( SkillTreeComponent& self, GameObjectManager& )
        { (void)self.openSkillTree(); } ); // 이미 열려 있으면 아무 일도 없다
    }

    void SkillTreeComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    bool SkillTreeComponent::openSkillTree()
    {
        UISubsystem* const pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        const bool         bCanOpen = pUI != nullptr && getOwner().getComponent<CharacterGrowthComponent>() != nullptr;
        if ( bCanOpen == false || isScreenOpen() )
            return false;
        _screen = RowPanelScreen::openOwned<&SkillTreeComponent::populateRows>( *pUI, _panelDocument.path(), *this );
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
                outListRow.push_back( PanelRow{ label.addText( "detail", builder.view() ).str(), skill._id, hashed_string( SW_FUNCTION_NAME_TEXT( SkillTreeComponent, rankUp ) ), 0, result == SkillResult::Ok } );
                if ( rank == 0 || tree._resetCost > 0 ) // 되돌리기에 값을 받는 트리는 한 랭크씩 거저 내리지 못한다
                    continue;
                builder.clear();
                builder.appendFormat( "    %#  -1", skill._id.c_str() );
                outListRow.push_back( SkillTreeComponentInternal::makeRow( builder.view(), skill._id, SW_FUNCTION_NAME_TEXT( SkillTreeComponent, rankDown ) ) );
            }
            const string reset = SW_LOCALIZED_MESSAGE( "SkillTree", "Reset" ).addText( "tree", tree._id.c_str() ).addInteger( "cost", tree._resetCost ).str();
            outListRow.push_back( PanelRow{ reset, hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( SkillTreeComponent, resetTree ) ), treeIndex, state->getSpentPoints() > 0 } );
        }
        for ( int32 slot = 0; slot < kPresetSlotCount; ++slot )
        {
            const bool   bSaved = VectorUtil::containsBy<&GrowthSkillPreset::_slot>( pGrowth->getState()._listSkillPreset, slot );
            const string save   = SW_LOCALIZED_MESSAGE( "SkillTree", "SavePreset" ).addInteger( "slot", slot + 1 ).str();
            outListRow.push_back( PanelRow{ save, hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( SkillTreeComponent, savePreset ) ), slot, pGrowth->getState()._listSkillRank.empty() == false } );
            outListRow.push_back( PanelRow{ SW_LOCALIZED_MESSAGE( "SkillTree", "LoadPreset" ).addInteger( "slot", slot + 1 ).str(), hashed_string{}, hashed_string( SW_FUNCTION_NAME_TEXT( SkillTreeComponent, loadPreset ) ), slot, bSaved } );
        }
        vector<hashed_string> listMet;
        for ( int32 treeIndex = 0; treeIndex < treeCount; ++treeIndex )
        {
            const SkillTreeDef* const pTree = pGrowth->loadSkillTreeDef( treeIndex );
            if ( pTree == nullptr )
                continue;
            for ( const SkillDef& skill : pTree->_listSkill )
            {
                if ( skill._listEvolution.empty() || pGrowth->findSkillRank( skill._id ) == 0 )
                    continue;
                if ( pGrowth->canDevolveSkill( skill._id ) )
                {
                    const string revert = SW_LOCALIZED_MESSAGE( "SkillTree", "Revert" ).addText( "skill", skill._id.c_str() ).addText( "form", SkillForm::findAbility( pGrowth->getState()._listSkillForm, skill ).c_str() ).str();
                    outListRow.push_back( PanelRow{ revert, skill._id, hashed_string( SW_FUNCTION_NAME_TEXT( SkillTreeComponent, devolve ) ) } );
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
                    outListRow.push_back( SkillTreeComponentInternal::makeRow( builder.view(), skill._id, SW_FUNCTION_NAME_TEXT( SkillTreeComponent, evolve ), branch, VectorUtil::contains( listMet, targetID ) ) );
                }
            }
        }
    }

    bool SkillTreeComponent::pickSkillRow( int32 row )
    {
        return RowPanelScreen::pressRow<&SkillTreeComponent::populateRows>( *this, row );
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
        const SkillDef* const           pSkill  = pGrowth != nullptr ? pGrowth->loadSkillDef( id ) : nullptr;
        const bool                      bBranch = pSkill != nullptr && VectorUtil::isValidIndex( pSkill->_listEvolution, argument );
        return bBranch && pGrowth->evolveSkill( id, pSkill->_listEvolution[static_cast<size_t>( argument )]._targetID );
    }

    bool SkillTreeComponent::devolve( const hashed_string& id, int32 /*argument*/ )
    {
        CharacterGrowthComponent* const pGrowth = getOwner().getComponent<CharacterGrowthComponent>();
        return pGrowth != nullptr && pGrowth->devolveSkill( id );
    }
} // namespace sw

#include "SkillTreeComponent.cpp.gen.inl"
