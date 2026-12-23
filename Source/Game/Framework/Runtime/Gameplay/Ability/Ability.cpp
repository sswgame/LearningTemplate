#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityTask.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    Ability::Ability()
        : _def{}
        , _triggerEventData{}
        , _listTask{}
        , _pAbilitySystem{ nullptr }
        , _specHandle{}
        , _level{ 1 }
        , _activationSerial{ 0 }
        , _taskTickDepth{ 0 }
        , _bActive{ SW_FALSE }
        , _bTriggeredByEvent{ SW_FALSE }
        , _bInputPressed{ SW_FALSE }
        , _bEnding{ SW_FALSE }
        , _bRestoringActivation{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const TypeInfo* Ability::getTypeInfo() const
    {
        return StaticType();
    }

    Ability::~Ability()
    {
        // 컴포넌트는 어빌리티를 지우기 전에 끝내고(`retireAbilitySpec`) 작업을 비운다. 여기서는 남은 작업이 등록한 구독만 확실히 해제한다.
        for ( unique_ptr<AbilityTask>& pTask : _listTask )
        {
            if ( pTask != nullptr )
                pTask->finish( true );
        }
        _listTask.clear();
    }

    bool Ability::canActivateAbility( const AbilityEventData* /*pTriggerEvent*/ ) const
    {
        return true;
    }

    void Ability::onEndAbility( bool /*bWasCancelled*/ )
    {
    }

    void Ability::onTickAbility( float32 /*deltaTime*/ )
    {
    }

    void Ability::onGranted()
    {
    }

    void Ability::onRemoved()
    {
    }

    void Ability::onInputPressed()
    {
    }

    void Ability::onInputReleased()
    {
    }

    bool Ability::commitAbility()
    {
        if ( _pAbilitySystem == nullptr || isActive() == false )
            return false;
        if ( isRestoringActivation() )
            return true; // 비용은 이미 치렀고 쿨다운 이펙트는 복원한 상태에 들어 있다
        if ( isOnCooldown() || canAffordCost() == false )
            return false;

        if ( _def._pCostEffect != nullptr )
            (void)_pAbilitySystem->applyGameplayEffectSpecToSelf( _pAbilitySystem->makeOutgoingSpec( _def._pCostEffect, _level ) ); // 막혀도 커밋은 성립한다
        if ( _def._pCooldownEffect != nullptr )
            // 막혀도 커밋은 성립한다. 쿨다운 이펙트가 면역으로 막히면 쿨다운 없이 진행한다
            (void)_pAbilitySystem->applyGameplayEffectSpecToSelf( _pAbilitySystem->makeOutgoingSpec( _def._pCooldownEffect, _level ) );
        return true;
    }

    bool Ability::commitOrCancelAbility()
    {
        if ( commitAbility() )
            return true;
        cancelAbility();
        return false;
    }

    bool Ability::canAffordCost() const
    {
        if ( _pAbilitySystem == nullptr || _def._pCostEffect == nullptr )
            return true;
        return _pAbilitySystem->canApplyAttributeModifiers( _pAbilitySystem->makeOutgoingSpec( _def._pCostEffect, _level ) );
    }

    bool Ability::isOnCooldown() const
    {
        if ( _pAbilitySystem == nullptr || _def._pCooldownEffect == nullptr )
            return false;
        return _pAbilitySystem->getOwnedTagCounts().hasAnyMatchingTags( _def._pCooldownEffect->_grantedTags );
    }

    float32 Ability::getCooldownRemaining() const
    {
        if ( _pAbilitySystem == nullptr || _def._pCooldownEffect == nullptr )
            return 0.0f;
        return _pAbilitySystem->findLongestRemainingTimeWithGrantedTags( _def._pCooldownEffect->_grantedTags );
    }

    void Ability::endAbility()
    {
        finishActivation( false );
    }

    void Ability::cancelAbility()
    {
        finishActivation( true );
    }

    optional<float32> Ability::getParameter( const hashed_string& name ) const
    {
        const auto mapIter = _def._mapParameter.find( name );
        if ( mapIter == _def._mapParameter.end() )
            return nullopt;
        return mapIter->second;
    }

    hashed_string Ability::getNameParameter( const hashed_string& name ) const
    {
        const auto mapIter = _def._mapNameParameter.find( name );
        return mapIter != _def._mapNameParameter.end() ? mapIter->second : hashed_string{};
    }

    GameObject* Ability::getAvatar() const
    {
        return _pAbilitySystem != nullptr ? &_pAbilitySystem->getOwner() : nullptr;
    }

    AbilityEffectSpec Ability::makeOutgoingSpec( const hashed_string& effectID ) const
    {
        if ( _pAbilitySystem == nullptr )
            return AbilityEffectSpec{};
        AbilityEffectSpec spec       = _pAbilitySystem->makeOutgoingSpecByID( effectID, _level );
        spec._context._sourceAbility = _def._id;
        return spec;
    }

    // 다시 세우는 발동은 이펙트를 걸지 않는다. 그때 건 이펙트(주인 · 대상 것 모두)는 복원한 상태에 이미 들어 있다.
    // 핸들은 그 복원한 이펙트의 것을 돌려준다. 핸들을 들고 있다가 끝날 때 떼는 어빌리티가 처음 발동과 같은 이펙트를 뗀다.
    ActiveEffectHandle Ability::applyEffectSpecToOwner( const AbilityEffectSpec& spec )
    {
        if ( _pAbilitySystem == nullptr || spec.isValid() == false )
            return ActiveEffectHandle{};
        if ( isRestoringActivation() )
            return _pAbilitySystem->findActiveEffectFromSource( spec._pDef->_id, spec._context._sourceName );
        return _pAbilitySystem->applyGameplayEffectSpecToSelf( spec );
    }

    ActiveEffectHandle Ability::applyEffectSpecToTarget( const AbilityEffectSpec& spec, const AbilitySystemComponent* pTarget )
    {
        if ( _pAbilitySystem == nullptr )
            return ActiveEffectHandle{};
        if ( isRestoringActivation() )
            return pTarget != nullptr && spec.isValid() ? pTarget->findActiveEffectFromSource( spec._pDef->_id, spec._context._sourceName ) : ActiveEffectHandle{};
        return _pAbilitySystem->applyGameplayEffectSpecToTarget( spec, pTarget );
    }

    void Ability::applyEffectSpecToTarget( const AbilityEffectSpec& spec, GameObjectHandle target )
    {
        if ( _pAbilitySystem != nullptr && isRestoringActivation() == false )
            _pAbilitySystem->applyGameplayEffectSpecToTarget( spec, target );
    }

    AbilityTask* Ability::addTask( unique_ptr<AbilityTask> pTask )
    {
        const bool bCannotAddTask = pTask == nullptr || isActive() == false || _bEnding == SW_TRUE;
        if ( bCannotAddTask )
            return nullptr;

        AbilityTask* pRaw = pTask.get();
        pRaw->_pAbility   = this;
        _listTask.push_back( std::move( pTask ) );

        // 시작하는 도중에 콜백이 어빌리티를 바로 끝낼 수 있다. 그동안은 목록에서 지우지 않는다.
        ++_taskTickDepth;
        pRaw->onActivate();
        --_taskTickDepth;
        const bool bFinished = pRaw->isFinished(); // 지운 뒤에는 읽을 수 없다
        removeFinishedTasks();
        return bFinished ? nullptr : pRaw;
    }

    AbilityTask* Ability::waitDelay( Duration delay, const Delegate<void()>& onFinished )
    {
        return addTask( make_unique<AbilityTaskWaitDelay>( delay, onFinished ) );
    }

    AbilityTask* Ability::waitGameplayEvent( TagID eventTag, const Delegate<void( const AbilityEventData& )>& onEvent, bool bOnlyTriggerOnce )
    {
        return addTask( make_unique<AbilityTaskWaitEvent>( eventTag, onEvent, bOnlyTriggerOnce ) );
    }

    uint32 Ability::getActiveTaskCount() const
    {
        return static_cast<uint32>(
            ContainerUtil::countIf( _listTask, []( const unique_ptr<AbilityTask>& pTask )
        { return pTask != nullptr && pTask->isFinished() == false; } ) );
    }

    void Ability::linkToAbilitySystem( AbilitySystemComponent* pAbilitySystem, AbilitySpecHandle specHandle, int32 level )
    {
        _pAbilitySystem = pAbilitySystem;
        _specHandle     = specHandle;
        _level          = level;
    }

    void Ability::beginActivation( const AbilityEventData* pTriggerEvent )
    {
        _bActive           = SW_TRUE;
        _bEnding           = SW_FALSE;
        _bTriggeredByEvent = pTriggerEvent != nullptr ? SW_TRUE : SW_FALSE;
        _triggerEventData  = pTriggerEvent != nullptr ? *pTriggerEvent : AbilityEventData{};
        ++_activationSerial;

        if ( _pAbilitySystem != nullptr )
            _pAbilitySystem->handleAbilityActivated( *this );
        activateAbility( pTriggerEvent );
    }

    bool Ability::captureActivation( vector<uint8>& outBytes )
    {
        outBytes.clear();
        Archive archive;
        {
            StateIO          io( archive );
            uint8            bTriggered = _bTriggeredByEvent;
            AbilityEventData event      = _triggerEventData;
            serializeTriggerEvent( io, bTriggered, event );
            serializeActivation( io ); // 쓰기는 값을 바꾸지 않는다(`StateIO::writeObject` 와 같은 약속)
        }
        if ( archive.isOk() == false )
            return false; // 한도를 넘었거나 작업이 쓰다 실패했다 — 잘린 바이트를 싣지 않는다
        archive.writeData( outBytes );
        return true;
    }

    bool Ability::resumeActivation( bool bInputPressed, const vector<uint8>& activationBytes )
    {
        Archive          archive( activationBytes.data(), static_cast<uint64>( activationBytes.size() ) );
        StateIO          io( archive );
        uint8            bTriggered = SW_FALSE;
        AbilityEventData event;
        serializeTriggerEvent( io, bTriggered, event );
        if ( io.isOk() == false )
            return false; // 아직 아무것도 바꾸지 않았다

        _bInputPressed        = bInputPressed ? SW_TRUE : SW_FALSE;
        _bRestoringActivation = SW_TRUE;
        beginActivation( bTriggered == SW_TRUE ? &event : nullptr ); // 같은 이벤트로 다시 세워야 이벤트를 읽는 구현이 같은 단계 · 같은 작업을 만든다
        _bRestoringActivation = SW_FALSE;
        if ( isActive() == false )
            return false; // 다시 세우는 `activateAbility` 가 바로 끝냈다 — 기록과 다른 단계다

        serializeActivation( io );
        io.end();
        if ( io.isOk() )
            return true;
        cancelAbility();
        return false;
    }

    void Ability::serializeTriggerEvent( StateIO& io, uint8& inoutTriggered, AbilityEventData& inoutEvent ) const
    {
        io.flag( inoutTriggered );
        if ( inoutTriggered == SW_FALSE || io.isOk() == false )
            return;
        // 태그는 표 철자로 싣고, 표에 없는 이름은 읽기를 거절한다(`StateIO::declaredName`).
        const auto serializeTags = [&io]( TagContainer& inoutTags )
        {
            vector<TagID> listTag = inoutTags.getTags();
            io.list( listTag );
            if ( io.isWriting() || io.isOk() == false )
                return;
            inoutTags.clear();
            for ( const TagID tag : listTag )
            {
                inoutTags.addTag( tag );
            }
        };
        TagID eventTag = inoutEvent._eventTag;
        io.value( eventTag );
        io.value( inoutEvent._magnitude );
        serializeTags( inoutEvent._instigatorTags );
        serializeTags( inoutEvent._targetTags );
        // 핸들은 실행마다 다른 값이라 주인(이 어빌리티의 아바타)을 가리킬 때만 그 뜻으로 싣는다. 다른 오브젝트는 무효 핸들로 다시 세운다.
        const GameObject*      pAvatar     = getAvatar();
        const GameObjectHandle owner       = pAvatar != nullptr ? pAvatar->getHandle() : GameObjectHandle{};
        uint8                  bInstigator = owner.isValid() && inoutEvent._instigator == owner ? SW_TRUE : SW_FALSE;
        uint8                  bTarget     = owner.isValid() && inoutEvent._target == owner ? SW_TRUE : SW_FALSE;
        io.flag( bInstigator );
        io.flag( bTarget );
        if ( io.isWriting() || io.isOk() == false )
            return;
        inoutEvent._eventTag   = eventTag;
        inoutEvent._instigator = bInstigator == SW_TRUE ? owner : GameObjectHandle{};
        inoutEvent._target     = bTarget == SW_TRUE ? owner : GameObjectHandle{};
    }

    void Ability::serializeActivation( StateIO& io )
    {
        uint32 taskCount = getActiveTaskCount();
        io.value( taskCount );
        if ( io.check( taskCount == getActiveTaskCount() ) == false )
            return; // 다시 세운 발동이 다른 단계의 작업을 만들었다 — 단계를 바꾸는 구현은 재정의한다
        for ( const unique_ptr<AbilityTask>& pTask : _listTask )
        {
            if ( pTask != nullptr && pTask->isFinished() == false )
                pTask->serializeState( io );
        }
    }

    void Ability::finishActivation( bool bWasCancelled )
    {
        if ( isActive() == false || _bEnding == SW_TRUE )
            return;
        _bEnding = SW_TRUE;

        endAllTasks();
        _bActive = SW_FALSE;
        if ( _pAbilitySystem != nullptr )
            _pAbilitySystem->handleAbilityEnded( *this, bWasCancelled );
        onEndAbility( bWasCancelled );
        _bEnding = SW_FALSE;
    }

    void Ability::updateAbility( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( isActive() == false )
            return;

        // 작업 콜백이 어빌리티를 끝내거나 새 작업을 붙일 수 있다. 그래서 인덱스로 순회하고(붙인 작업은 다음 틱부터 돈다), 지우기는 순회가 끝난 뒤에 한다.
        const uint32 serial    = _activationSerial;
        const size_t taskCount = _listTask.size();
        ++_taskTickDepth;
        for ( size_t taskIndex = 0; taskIndex < taskCount && taskIndex < _listTask.size(); ++taskIndex )
        {
            AbilityTask* pTask = _listTask[taskIndex].get();
            if ( pTask != nullptr && pTask->isFinished() == false )
                pTask->onTick( frameTime );
            if ( isActive() == false || serial != _activationSerial )
                break;
        }
        --_taskTickDepth;
        removeFinishedTasks();

        // 작업이 어빌리티를 끝냈거나 다시 시작했으면 이번 틱의 `onTickAbility` 는 건너뛴다. 끝난 발동에는 틱을 주지 않는다.
        if ( isActive() && serial == _activationSerial )
            onTickAbility( deltaTime );
    }

    void Ability::setInputPressed( bool bPressed )
    {
        const uint8 bNewPressed = bPressed ? SW_TRUE : SW_FALSE;
        if ( _bInputPressed == bNewPressed )
            return;
        _bInputPressed = bNewPressed;
        if ( isActive() == false )
            return;
        if ( bPressed )
            onInputPressed();
        else
            onInputReleased();
    }

    void Ability::removeFinishedTasks()
    {
        if ( _taskTickDepth > 0 )
            return;
        VectorUtil::removeIf( _listTask, []( const unique_ptr<AbilityTask>& pTask )
        { return pTask == nullptr || pTask->isFinished(); } );
    }

    void Ability::endAllTasks()
    {
        // 붙인 순서대로 끝낸다. `finish` 가 구독을 해제하므로 그 뒤로는 어떤 콜백도 오지 않는다.
        const size_t taskCount = _listTask.size();
        for ( size_t taskIndex = 0; taskIndex < taskCount && taskIndex < _listTask.size(); ++taskIndex )
        {
            AbilityTask* pTask = _listTask[taskIndex].get();
            if ( pTask != nullptr )
                pTask->finish( true );
        }
        removeFinishedTasks();
    }

    void ApplyEffectsAbility::activateAbility( const AbilityEventData* pTriggerEvent )
    {
        if ( commitOrCancelAbility() == false )
            return;

        AbilitySystemComponent* pAbilitySystem = getAbilitySystem();
        const hashed_string     selfEffect     = getNameParameter( "selfEffect" );
        if ( pAbilitySystem != nullptr && selfEffect.empty() == false )
            (void)applyEffectSpecToOwner( makeOutgoingSpec( selfEffect ) ); // 대상 태그에 막혀도 어빌리티는 끝난다

        const hashed_string targetEffect       = getNameParameter( "targetEffect" );
        const bool          bApplyTargetEffect = pAbilitySystem != nullptr && targetEffect.empty() == false && pTriggerEvent != nullptr;
        if ( bApplyTargetEffect )
        {
            // 상대는 이벤트의 "다른 쪽" 이다. 받은 이벤트(`_target` 이 주인 자신인 피격)이면 일으킨 쪽이고, 보낸 이벤트이면 받은 쪽이다.
            const GameObject&        owner         = pAbilitySystem->getOwner();
            const GameObjectManager* pManager      = pAbilitySystem->findManager();
            const bool               bTargetIsSelf = ( pTriggerEvent->_target.isValid() == false || pTriggerEvent->_target == owner.getHandle() );
            const GameObjectHandle   targetHandle  = bTargetIsSelf ? pTriggerEvent->_instigator : pTriggerEvent->_target;
            // 상대는 남의 오브젝트라 틱 안에서 컴포넌트를 찾지 않고 핸들로 넘긴다 — 찾기 · 적용은 틱 밖이면 바로, 틱 중이면 틱 뒤다.
            // 상대가 이미 사라졌거나(죽은 공격자) 어빌리티 시스템이 없는 것(함정)은 게임 중 흔한 일이다 — 언리얼 GAS 도 조용히 넘긴다.
            if ( pManager != nullptr && targetHandle.isValid() )
                applyEffectSpecToTarget( makeOutgoingSpec( targetEffect ), targetHandle );
            else
                SW_LOG_TRACE_ID( "Ability.ApplyEffectsTriggerEventNo", "ApplyEffects '%#': the trigger event has no target with an AbilitySystemComponent", getDef()._id.c_str() );
        }
        endAbility();
    }
} // namespace sw
