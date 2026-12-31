#include "pch.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    GameModeViewComponent::GameModeViewComponent( GameObject& owner, const GameModeViewBinding& binding )
        : Component{ owner }
        , _spawnBudget{}
        , _binding{ binding }
        , _gameMode{}
        , _listViewBatch{}
        , _hudViewModel{}
        , _shownViewRevision{ 0 }
        , _bTimeRunning{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    GameModeViewComponent::~GameModeViewComponent() = default;

    void GameModeViewComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        GameObject& owner = getOwner();
        _gameMode         = TComponentHandle<GameModeComponent>( _binding._pFind( owner ) );
    }

    void GameModeViewComponent::onEndPlay()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            destroyViews( *pManager );
            for ( const Batch& batch : _listViewBatch )
            {
                batch._pDestroy( batch._pBatch, *pManager );
            }
        }
        _hudViewModel.reset();    // 지워지는 뷰모델은 HUD 가 스스로 뗀다. 다음 플레이가 앞 플레이의 값으로 시작하지 않는다
        invalidateViewRevision(); // 걷은 모습은 다음 플레이의 첫 갱신이 다시 맞춘다
        Component::onEndPlay();
    }

    void GameModeViewComponent::beginViewBatches()
    {
        for ( const Batch& batch : _listViewBatch )
        {
            batch._pBegin( batch._pBatch );
        }
    }

    void GameModeViewComponent::endViewBatches( GameObjectManager& manager )
    {
        for ( const Batch& batch : _listViewBatch )
        {
            batch._pEnd( batch._pBatch, manager );
        }
    }

    bool GameModeViewComponent::tryStartSpawn()
    {
        if ( _spawnBudget.isExhausted() )
            return false;
        _spawnBudget.start();
        return true;
    }

    bool GameModeViewComponent::tryStartSpawn( const PrefabPool& pool )
    {
        return pool.hasIdle() || tryStartSpawn();
    }

    bool GameModeViewComponent::resizePooledViews( GameObjectManager& manager, PrefabPool& pool, size_t count, const utf8* pInstanceName, vector<GameObjectHandle>& inoutListView )
    {
        VectorUtil::removeIf( inoutListView, [&manager]( const GameObjectHandle& view )
        { return manager.resolveGameObject( view ) == nullptr; } );
        while ( inoutListView.size() > count )
        {
            pool.release( manager, inoutListView.back() );
            inoutListView.pop_back();
        }
        while ( inoutListView.size() < count )
        {
            if ( tryStartSpawn( pool ) == false )
                return false;
            const GameObject* const pObject = pool.acquire( manager, pInstanceName );
            if ( pObject == nullptr )
                return true;
            inoutListView.push_back( pObject->getHandle() );
        }
        return true;
    }

    bool GameModeViewComponent::consumeViewRevision( const GameModeComponent& gameMode )
    {
        const uint32 revision = gameMode.getViewRevision();
        if ( revision == _shownViewRevision )
            return false;
        _shownViewRevision = revision;
        return true;
    }

    void GameModeViewComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _gameMode.isValid() == false )
        {
            SW_LOG_ERROR_ID( "GameMode.ViewWithoutGameMode", "%# on '%#': its game mode is not in front of it on the same object - it does nothing", getTypeName().c_str(),
                             getOwnerName().c_str() );
        }
    }

    void GameModeViewComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _bTimeRunning = context.getDeltaTime().count() > 0.0f ? SW_TRUE : SW_FALSE; // 자기 칸 쓰기 — 명령 · 모습은 틱 뒤에 낸다
        context.deferPostTickOnComponent( *this, []( GameModeViewComponent& view, GameObjectManager& manager )
        { view.updateOpenGame( manager ); } );
    }

    void GameModeViewComponent::updateOpenGame( GameObjectManager& manager )
    {
        GameModeComponent* const pGameMode = manager.resolveComponent( _gameMode );
        if ( pGameMode == nullptr || pGameMode->isStarted() == false )
            return;
        // 리플레이를 기록하거나 트는 동안은 벽시계로 스폰을 다른 틱에 미루지 않는다(`ControlSystem::isReplayActive`).
        const ControlSystem* const pControl      = ControlSystem::find( manager );
        const bool                 bReplayActive = pControl != nullptr && pControl->isReplayActive();
        _spawnBudget                             = bReplayActive ? FrameTimeBudget{} : FrameTimeBudget::fromMicroseconds( _spawnBudgetMicroseconds );
        _binding._pUpdate( *this, manager, *pGameMode );
        // 결과 칸을 든 뷰모델과 판 디렉터가 만나면 결과 보임은 여기 한 곳이 넣는다. 키트는 칸도, 넣는 줄도 적지 않는다.
        const bool bShowsResult = _hudViewModel != nullptr && TypeCastUtil::isTypeDerivedFrom( _hudViewModel->getTypeInfo(), MatchHUDViewModel::StaticType() );
        if ( bShowsResult == false )
            return;
        const MatchGameModeComponent* const pMatch = TypeCastUtil::castTo<MatchGameModeComponent>( pGameMode );
        if ( pMatch != nullptr )
            static_cast<MatchHUDViewModel&>( *_hudViewModel ).setMatchResult( pMatch->getMatchResult() );
    }

    void GameModeViewComponent::dispatchInput( GameObjectManager& manager, GameModeComponent& gameMode )
    {
        const bool bInputBound = isTimeRunning() && _binding._pInput != nullptr;
        if ( bInputBound == false || gameMode.isAcceptingInput() == false )
            return;
        InputSubsystem* const pInput   = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        ControlSystem* const  pControl = ControlSystem::find( manager );
        const uint32          users    = _binding._inputUser == GameModeInputUser::Primary ? 1u : InputUsers::kMaxUsers;
        if ( pControl != nullptr && pControl->isPlayingBack() )
        {
            // 재생: 그 틱의 답이 기록에 있는 사용자만 부른다. 기록 때 입력 함수가 불린 틱 · 사용자와 같다.
            for ( uint32 user = 0; user < users; ++user )
            {
                const ControlIntent* const pRecorded = pControl->findPlaybackIntent( makeInputTrackName( user ) );
                ControlIntent              answered;
                if ( pRecorded != nullptr )
                    _binding._pInput( *this, GameModeInput( *pRecorded, answered, pInput, manager, user ), gameMode );
            }
            return;
        }
        if ( pInput == nullptr )
            return;
        // 일시정지 메뉴 같은 UI 가 먹은 입력은 보이지 않는다(`GameInputView`).
        const IInputCaptureQuery* const pCapture = GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>();
        for ( uint32 user = 0; user < MathUtil::min( users, pInput->getUsers().getCount() ); ++user )
        {
            const InputMap* const pUserMap = _binding._inputUser == GameModeInputUser::Primary ? &pInput->getInputMap() : pInput->getUsers().findMap( user );
            if ( pUserMap == nullptr )
                continue;
            ControlIntent answered;
            _binding._pInput( *this, GameModeInput( GameInputView( *pUserMap, pCapture ), answered, pInput, manager, user ), gameMode );
            if ( pControl != nullptr )
                pControl->recordGameModeInput( makeInputTrackName( user ), answered );
        }
    }

    UIViewModel& GameModeViewComponent::bindHUDViewModel( const TypeInfo* pType )
    {
        // 호출자가 돌려받은 참조를 청한 형식으로 내려 읽는다. 든 뷰모델이 그 형식이 아니면 이어 갈 수 없다(`TypeCastUtil::castTo` 와 같은 판정).
        if ( TypeCastUtil::isTypeDerivedFrom( _hudViewModel->getTypeInfo(), pType ) == false )
            FatalFormat::reportFatalError( "%# 은 HUD 뷰모델을 하나만 든다 - 든 것과 다른 형식으로 ensureHUDViewModel 을 불렀다", getTypeName().c_str() );
        IHUDViewModelBinder::bindIfPresent( getOwner(), _hudViewModel.get() );
        return *_hudViewModel;
    }

    namespace
    {
        MeshComponent* findBodyMesh( GameObjectManager& manager, const GameObjectHandle& body )
        {
            GameObject* const pObject = body.isValid() ? manager.resolveGameObject( body ) : nullptr;
            return pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        }
    } // namespace

    MeshComponent* GameModeViewComponent::placeBody( GameObjectManager& manager, const GameObjectHandle& body, const AbsolutePosition& center, const float3& scale )
    {
        MeshComponent* const pMesh = findBodyMesh( manager, body );
        if ( pMesh == nullptr )
            return nullptr;
        pMesh->setVisible( true );
        pMesh->setLocalScale( scale );
        pMesh->setWorldPosition( manager.getWorldOrigin().toLocal( center ) );
        return pMesh;
    }

    void GameModeViewComponent::placeRoot( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center, const float3& scale )
    {
        GameObject* const     pObject = object.isValid() ? manager.resolveGameObject( object ) : nullptr;
        SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
            return;
        pRoot->setLocalScale( scale );
        pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( center ) );
    }

    bool GameModeViewComponent::playEffect( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center )
    {
        GameObject* const   pObject = object.isValid() ? manager.resolveGameObject( object ) : nullptr;
        VFXComponent* const pEffect = pObject != nullptr ? pObject->getComponent<VFXComponent>() : nullptr;
        if ( pEffect == nullptr )
            return false;
        placeRoot( manager, object, center, float3{ 1.0f, 1.0f, 1.0f } );
        pEffect->play();
        return true;
    }

    bool GameModeViewComponent::playEffectOnStart( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center, bool bActive, uint8& bShown )
    {
        const bool bStarted = bActive && bShown == SW_FALSE;
        bShown              = bActive ? SW_TRUE : SW_FALSE;
        return bStarted && playEffect( manager, object, center );
    }

    void GameModeViewComponent::hideBody( GameObjectManager& manager, const GameObjectHandle& body )
    {
        MeshComponent* const pMesh = findBodyMesh( manager, body );
        if ( pMesh != nullptr )
            pMesh->setVisible( false );
    }

    hashed_string GameModeViewComponent::makeInputTrackName( uint32 localUser ) const
    {
        StringBuilder<constant::buffer::kMax256> name;
        // 한 오브젝트에 뷰가 여럿일 수 있다(벨모라: 모험 아바타 + 전투 뷰) — 뷰 형식 이름까지 넣어 트랙을 가른다.
        name.appendFormat( "%#.%#.%#", getOwnerName().view(), getTypeName().c_str(), localUser );
        return hashed_string( name.view() );
    }

    GameModeInput::GameModeInput( const GameInputView& live, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser )
        : GameModeInput( &live, nullptr, outIntent, pDevices, manager, localUser )
    {
    }

    GameModeInput::GameModeInput( const ControlIntent& recorded, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser )
        : GameModeInput( nullptr, &recorded, outIntent, pDevices, manager, localUser )
    {
    }

    GameModeInput::GameModeInput( const GameInputView* pLive, const ControlIntent* pRecorded, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser )
        : _pLive{ pLive }
        , _pRecorded{ pRecorded }
        , _outIntent{ outIntent }
        , _pDevices{ pDevices }
        , _manager{ manager }
        , _listSlot{}
        , _buttonCount{ 0 }
        , _eventCount{ 0 }
        , _valueCount{ 0 }
        , _bMoveUsed{ SW_FALSE }
        , _bCursorRead{ SW_FALSE }
        , _localUser{ localUser }
    {
    }

    bool GameModeInput::tryGetCursorPoint( const CameraDirectorComponent* pRig, float3& outPoint ) const
    {
        return tryProjectCursor( [pRig]( const float2& mouse, float3& point )
        { return pRig != nullptr && pRig->tryGetGroundPoint( mouse, 0.0f, point ); }, outPoint );
    }

    bool GameModeInput::tryGetCursorPoint( const GameObjectHandle& cameraObject, const float3& planeNormal, float3& outPoint ) const
    {
        return tryProjectCursor( [this, &cameraObject, &planeNormal]( const float2& mouse, float3& point )
        {
            const bool                   bPointerInUse = _pDevices->getActiveGlyphStyle() == InputGlyphStyle::KeyboardMouse || _pDevices->getVirtualCursor().isEnabled();
            GameObject* const            pObject       = cameraObject.isValid() ? _manager.resolveGameObject( cameraObject ) : nullptr;
            const CameraComponent* const pCamera       = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
            if ( bPointerInUse == false || pCamera == nullptr )
                return false;
            const CameraPose pose     = CameraPose::makePoseFromCamera( *pCamera );
            const Ray        ray      = CameraPose::computeScreenRay( pose, CameraPose::computeAspectRatio( *pCamera ), mouse );
            float32          distance = 0.0f;
            if ( Ray::intersectPlane( ray, float3{}, planeNormal, pose._farPlane, distance ) == false )
                return false;
            point = ray.getPoint( distance );
            return true;
        }, outPoint );
    }

    template <typename FN>
    bool GameModeInput::tryProjectCursor( const FN& findGround, float3& outPoint ) const
    {
        if ( _bCursorRead == SW_FALSE )
        {
            _bCursorRead = SW_TRUE;
            if ( _pLive != nullptr )
            {
                float3     point{};
                const bool bFound       = _pDevices != nullptr && findGround( _pDevices->getMousePositionNormalized(), point );
                _outIntent._cursorPoint = bFound ? optional<float3>( _manager.getWorldOrigin().toAbsolute( point ) ) : optional<float3>{};
            }
            else
            {
                _outIntent._cursorPoint = _pRecorded->_cursorPoint;
            }
            _outIntent.quantize(); // 읽기가 거절하는 값을 실제 플레이에서도 비운다
        }
        if ( _outIntent._cursorPoint.has_value() == false )
            return false;
        outPoint = *_outIntent._cursorPoint;
        return true;
    }

    float32& GameModeInput::findValueSlot( ControlIntent& intent, uint8 index )
    {
        return index == 0 ? intent._moveUp : intent._arrAnalog[index - 1];
    }

    float32 GameModeInput::readValueSlot( const ControlIntent& intent, uint8 index )
    {
        return index == 0 ? intent._moveUp : intent._arrAnalog[index - 1];
    }

    const GameModeInput::Slot* GameModeInput::getOrAssignSlot( const hashed_string& action, Query query ) const
    {
        if ( action.empty() && query != Query::Present ) // 장치를 쥐었는지(`isUserPresent`)는 액션 이름 없이 묻는다
            return nullptr;                              // 비운 액션은 이 판에 없는 입력이다 — 누르지 않음 · 0 으로 답하고 의도의 칸도 쓰지 않는다(뷰마다 빈 이름을 거르지 않는다)
        for ( const Slot& slot : _listSlot )
        {
            if ( slot._action == action && slot._query == query )
                return &slot;
        }
        // 새 칸은 읽은 차례로 정한다. 기록과 재생이 같은 차례로 읽으므로 같은 칸이다. 답은 원천에서 한 번 읽어 의도에 적고, 다시 읽으면 적은 값을 준다.
        constexpr uint8      kEventSlotCount  = static_cast<uint8>( ControlIntent::kTriggerIndexCount );
        constexpr uint8      kButtonSlotCount = static_cast<uint8>( ControlIntent::kButtonCount );
        constexpr uint8      kValueSlotCount  = static_cast<uint8>( 1 + ControlIntent::kAnalogCount ); // 위아래 + 아날로그
        const ControlIntent& recorded         = _pRecorded != nullptr ? *_pRecorded : _outIntent;      // 실제 입력이면 읽지 않는다
        Slot                 slot{ action, query, 0 };
        bool                 bAssigned = true;
        switch ( query )
        {
            case Query::Triggered:
            case Query::Pressed:
            {
                bAssigned = _eventCount < kEventSlotCount;
                if ( bAssigned == false )
                    break;
                slot._index        = _eventCount++;
                const bool bLive   = _pLive != nullptr && ( query == Query::Triggered ? _pLive->wasActionTriggered( action ) : _pLive->wasActionPressed( action ) );
                const bool bAnswer = _pLive != nullptr ? bLive : recorded.wasTriggered( slot._index );
                // shortcut: 한 틱의 발동은 의도 하나의 상한(`kMaxTriggers`, `addTrigger` 가 지킨다)까지다. 넘는 누름은 누르지 않은 것으로 답한다(기록 · 재생이 같은 답). 뷰가 한 틱에 더 많은 동시 누름을 받아야 하면 상한을 올린다.
                if ( bAnswer )
                    _outIntent.addTrigger( slot._index, 0.0f, 0.0f, ControlViewTick::makePresent() );
                break;
            }
            case Query::Down:
            case Query::Present:
            {
                bAssigned = _buttonCount < kButtonSlotCount;
                if ( bAssigned == false )
                    break;
                slot._index        = _buttonCount++;
                const bool bDevice = _pDevices != nullptr && _pDevices->getUsers().isConnected( _localUser );
                const bool bLive   = _pLive != nullptr && ( query == Query::Down ? _pLive->isActionDown( action ) : bDevice );
                _outIntent.setButton( slot._index, _pLive != nullptr ? bLive : recorded.isDown( slot._index ) );
                break;
            }
            case Query::Axis1D:
            {
                bAssigned = _valueCount < kValueSlotCount;
                if ( bAssigned == false )
                    break;
                slot._index                              = _valueCount++;
                findValueSlot( _outIntent, slot._index ) = _pLive != nullptr ? _pLive->getAxis1D( action ) : readValueSlot( recorded, slot._index );
                break;
            }
            case Query::Vector2D:
            {
                const float2 live = _pLive != nullptr ? _pLive->getVector2D( action ) : float2{};
                if ( _bMoveUsed == SW_FALSE )
                {
                    _bMoveUsed       = SW_TRUE;
                    slot._index      = kMoveSlot;
                    _outIntent._move = _pLive != nullptr ? live : recorded._move;
                    break;
                }
                bAssigned = _valueCount + 1 < kValueSlotCount;
                if ( bAssigned == false )
                    break;
                slot._index                              = _valueCount;
                _valueCount                              = static_cast<uint8>( _valueCount + 2 );
                const uint8 nextIndex                    = static_cast<uint8>( slot._index + 1 );
                findValueSlot( _outIntent, slot._index ) = _pLive != nullptr ? live._x : readValueSlot( recorded, slot._index );
                findValueSlot( _outIntent, nextIndex )   = _pLive != nullptr ? live._y : readValueSlot( recorded, nextIndex );
                break;
            }
        }
        if ( bAssigned == false )
        {
            SW_LOG_ERROR_ID( "GameModeInput.SlotsFull", "Game mode input: action '%#' finds no free intent slot (%# presses, %# holds, %# axis values per input call) - it reads as not pressed",
                             action.c_str(), kEventSlotCount, kButtonSlotCount, kValueSlotCount );
            return nullptr;
        }
        // 폰 의도와 같은 양자화 — 실제 플레이도 파일을 거친 값으로 답해야 재생과 같은 답이다.
        _outIntent.quantize();
        _listSlot.push_back( slot );
        return &_listSlot.back();
    }

    bool GameModeInput::wasActionTriggered( const hashed_string& action ) const
    {
        const Slot* const pSlot = getOrAssignSlot( action, Query::Triggered );
        return pSlot != nullptr && _outIntent.wasTriggered( pSlot->_index );
    }

    bool GameModeInput::wasActionPressed( const hashed_string& action ) const
    {
        const Slot* const pSlot = getOrAssignSlot( action, Query::Pressed );
        return pSlot != nullptr && _outIntent.wasTriggered( pSlot->_index );
    }

    bool GameModeInput::isActionDown( const hashed_string& action ) const
    {
        const Slot* const pSlot = getOrAssignSlot( action, Query::Down );
        return pSlot != nullptr && _outIntent.isDown( pSlot->_index );
    }

    float2 GameModeInput::getVector2D( const hashed_string& action ) const
    {
        const Slot* const pSlot = getOrAssignSlot( action, Query::Vector2D );
        if ( pSlot == nullptr )
            return float2{};
        if ( pSlot->_index == kMoveSlot )
            return _outIntent._move;
        return float2{ readValueSlot( _outIntent, pSlot->_index ), readValueSlot( _outIntent, static_cast<uint8>( pSlot->_index + 1 ) ) };
    }

    bool GameModeInput::isUserPresent() const
    {
        const Slot* const pSlot = getOrAssignSlot( hashed_string{}, Query::Present );
        return pSlot != nullptr && _outIntent.isDown( pSlot->_index );
    }

    const GameModeComponent* GameModeViewComponent::findGameMode( const GameObjectManager& manager ) const
    {
        return manager.resolveComponent( _gameMode );
    }
} // namespace sw
