#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<LifeCareerComponent> s_lifeCareerStateRegistration{ "LifeCareerComponent" };
    } // namespace

    LifeCareerComponent::LifeCareerComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( true );
    }

    void LifeCareerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( LifeCareerComponent& life, GameObjectManager& manager )
        {
            const GameStateComponent* const pState = GameStateComponent::findOpen( &manager );
            if ( pState == nullptr )
                return;
            GameObject&           owner  = life.getOwner();
            NeedsComponent* const pNeeds = owner.getComponent<NeedsComponent>();
            const int32           passed = life.advanceDay( pState->getClock().getDay() );
            // 욕구는 프레임 시간으로만 줄어 `AdvanceGameTime` 이 건너뛴 밤을 모른다 — 지난 날마다 여기서 회복한다.
            const bool bRecover = pNeeds != nullptr && life._dawnNeedAction.empty() == false;
            for ( int32 day = 0; bRecover && day < passed; ++day )
            {
                (void)pNeeds->applyAction( life._dawnNeedAction );
            }
            const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
            if ( pInput == nullptr )
                return;
            const bool bJoin = life._joinAction.empty() == false && pInput->getInputMap().wasActionTriggered( life._joinAction );
            if ( bJoin && life._listCareer.empty() == false )
            {
                // 지금 직업 다음 것을 고른다(직업이 없으면 첫 직업).
                const LifeCareerDef* const pCurrent = life.findCareer();
                const size_t               next     = pCurrent != nullptr ? static_cast<size_t>( pCurrent - life._listCareer.data() ) + 1 : 0;
                (void)life.joinCareer( life._listCareer[next % life._listCareer.size()]._id );
            }
            if ( life._shiftAction.empty() || pInput->getInputMap().wasActionTriggered( life._shiftAction ) == false )
                return;
            const optional<int32> pay    = life.takeShift( life.getMood(), owner.getComponent<LifeSkillComponent>() );
            const bool            bCosts = pNeeds != nullptr && life._shiftNeedAction.empty() == false;
            if ( pay.has_value() && bCosts )
                (void)pNeeds->applyAction( life._shiftNeedAction );
            WalletComponent* const pWallet = owner.getComponent<WalletComponent>();
            if ( pay.value_or( 0 ) > 0 && pWallet != nullptr )
                (void)pWallet->getWallet().add( pWallet->getCurrency(), *pay );
        } );
    }

    float32 LifeCareerComponent::getMood() const
    {
        const NeedsComponent* const pNeeds = getOwner().getComponent<NeedsComponent>();
        return pNeeds != nullptr ? pNeeds->getLowestRatio() : 1.0f;
    }

    string LifeCareerComponent::makeSummary() const
    {
        // 현지화 메시지다(글 위젯이 그릴 때 푼다). 단계 · 직업은 데이터의 id 그대로다.
        if ( _career.empty() )
            return SW_LOCALIZED_MESSAGE( "LifeCareer", "SummaryNoJob" ).addText( "stage", getStageName().c_str() ).addInteger( "generation", _generation ).str();
        return SW_LOCALIZED_MESSAGE( "LifeCareer", "Summary" )
            .addText( "stage", getStageName().c_str() )
            .addInteger( "generation", _generation )
            .addText( "career", _career.c_str() )
            .addInteger( "level", getCareerLevel() )
            .addInteger( "performance", _performance )
            .addInteger( "full", kFullPerformance )
            .str();
    }

    string LifeCareerComponent::describeSummary() const
    {
        return LocalizedText::resolveNow( makeSummary() );
    }

    int32 LifeCareerComponent::advanceDay( int32 day )
    {
        if ( day <= _lastDay )
            return 0;
        const int32 passed = _lastDay < 0 ? 0 : day - _lastDay;
        // 지난 날 가운데 근무하지 않은 날만 결근이다.
        const int32 attended = _lastShiftDay == _lastDay && passed > 0 ? 1 : 0;
        _lastDay             = day;
        if ( passed == 0 )
            return 0;
        _ageDays += passed;
        const int32 lifeDays = computeLifeDays();
        if ( lifeDays > 0 && _ageDays >= lifeDays )
        {
            // 한 번에 여러 세대를 건너뛸 수 있다(긴 시간 건너뛰기) — 남은 날이 지금 세대의 나이다.
            _generation += _ageDays / lifeDays;
            _ageDays %= lifeDays;
            _career      = hashed_string{};
            _performance = 0;
            SW_LOG_INFO_ID( "Career.Succession", "[Life] generation %# begins", _generation );
            return passed;
        }
        if ( _career.empty() )
            return passed;
        _performance                     = MathUtil::max( 0, _performance - ( passed - attended ) * _missedShiftLoss );
        const LifeStageDef* const pStage = findStage();
        if ( pStage == nullptr || pStage->_bEmployable == false )
            _career = hashed_string{}; // 은퇴
        return passed;
    }

    bool LifeCareerComponent::joinCareer( const hashed_string& careerID )
    {
        const LifeStageDef* const  pStage   = findStage();
        const LifeCareerDef* const pCareer  = VectorUtil::findBy<&LifeCareerDef::_id>( _listCareer, careerID );
        const bool                 bCanJoin = pStage != nullptr && pStage->_bEmployable && pCareer != nullptr;
        const bool                 bOpening = bCanJoin && pCareer->_listLevel.empty() == false;
        if ( bOpening == false || _career == careerID )
            return false;
        _career      = careerID;
        _careerLevel = 0;
        _performance = kStartPerformance;
        return true;
    }

    optional<int32> LifeCareerComponent::takeShift( float32 mood, const LifeSkillComponent* pSkills )
    {
        const LifeCareerDef* const pCareer = findCareer();
        const bool                 bDue    = pCareer != nullptr && _lastShiftDay != _lastDay;
        if ( bDue == false )
            return nullopt;
        _lastShiftDay          = _lastDay;
        const int32 levelCount = static_cast<int32>( pCareer->_listLevel.size() );
        // 저장된 직급이 데이터보다 높으면(패치로 줄었다) 마지막 직급이다.
        _careerLevel    = MathUtil::min( _careerLevel, levelCount - 1 );
        const int32 pay = pCareer->_listLevel[static_cast<size_t>( _careerLevel )]._pay;
        _earned += pay;
        _performance = MathUtil::min( kFullPerformance, _performance + MathUtil::roundToInt<int32>( static_cast<float32>( _shiftPerformance ) * MathUtil::clamp( mood, 0.0f, 1.0f ) ) );
        if ( _performance < kFullPerformance || _careerLevel + 1 >= levelCount )
            return pay;
        const LifeCareerLevelDef& next       = pCareer->_listLevel[static_cast<size_t>( _careerLevel ) + 1];
        const int32               skillLevel = pSkills != nullptr ? pSkills->getLevel( next._skill ) : 1;
        if ( skillLevel >= next._skillLevel )
        {
            ++_careerLevel;
            _performance = kStartPerformance;
        }
        return pay;
    }

    const LifeStageDef* LifeCareerComponent::findStage() const
    {
        int32 end = 0;
        for ( const LifeStageDef& stage : _listStage )
        {
            end += stage._days;
            if ( stage._days == 0 || _ageDays < end )
                return &stage;
        }
        return nullptr;
    }

    int32 LifeCareerComponent::computeLifeDays() const
    {
        int32 total = 0;
        for ( const LifeStageDef& stage : _listStage )
        {
            if ( stage._days == 0 )
                return 0;
            total += stage._days;
        }
        return total;
    }

    hashed_string LifeCareerComponent::getStageName() const
    {
        const LifeStageDef* const pStage = findStage();
        return pStage != nullptr ? pStage->_id : hashed_string{};
    }

    const LifeCareerDef* LifeCareerComponent::findCareer() const
    {
        return _career.empty() ? nullptr : VectorUtil::findBy<&LifeCareerDef::_id>( _listCareer, _career );
    }

    void LifeCareerComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }
} // namespace sw
