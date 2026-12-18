#include "pch.h"

#include "Engine/Input/Map/InputMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"

#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/ActionBinding.h"
#include "Engine/Input/Map/InputMapParams.h"
#include "Engine/Input/Virtual/VirtualCursor.h"
#include "Engine/InputCore/GamepadButton.h"
#include "Engine/InputCore/Key.h"

/**
 * @file InputMap.cpp
 * @brief InputMap 의 정의 데이터(수명 주기, 바인딩 등록, 레이어 스택, 리바인드, 정의 조회)를 구현합니다.
 *
 * InputMap 은 책임마다 파일이 나뉜다(언리얼 Enhanced Input 이 매핑 컨텍스트 데이터 · 플레이어 입력 평가 · 에셋 직렬화를 가르는 나눔).
 *  - InputMap.cpp: 정의 데이터 — 생성자, bind*() 등록, 레이어 스택(pushLayer · enableLayer), 리바인드, 정의 조회.
 *  - InputMapEvaluate.cpp: 평가기 · 상태 — update() 가 매 프레임 도는 상태 머신과 is/wasActionXxx() 상태 조회.
 *  - InputMapAsset.cpp: InputMap XML 정의 · 묶음의 로드와 저장.
 *  - InputBinding.cpp: 바인딩 종류 표(`BindingKinds`).
 * 맵이 들고 있거나 맵을 읽는 협력 클래스 — 앞의 둘(InputActionBuffer · InputAccessibilitySettings)은 이 파일 끝에 정의가 있다.
 *  - InputActionBuffer: 선입력 버퍼링과 격투 게임식 커맨드 시퀀스, 패턴 판정(맵이 들고 프레임마다 진행).
 *  - InputGlyphResolver: 액션을 UI 프롬프트 문자열("[ E ]" 등)로 바꾸는 글리프 조회(상태 없음).
 *  - InputAccessibilitySettings: 감도 · 축 반전 · 데드존 · 토글 액션(맵이 들고, 맵을 다시 읽어도 남는다).
 *  - InputRemapSerializer: 플레이어 리매핑 파일(`<UserBindings>`)의 쓰기 · 읽기. 두 형식이 함께 쓰는 `<action>` 원소 읽기 · 쓰기는 InputMapXML(스키마 InputMapParams.h).
 */

namespace sw
{
    namespace
    {
        /**
         * @brief 다시 잡으려는 슬롯과 겹치는 이 바인딩의 슬롯 번호입니다. 겹치지 않으면 없음입니다.
         * @details 키 하나로 다시 잡는 슬롯이 있는 종류(단일 슬롯, Chord 의 방아쇠, Shortcut)는 그 슬롯만 본다. Chord 의 수식 키(Ctrl)는
         *          다른 액션이 단독으로 써도 겹침이 아니다. 그런 슬롯이 없는 합성 축과 2D 합성은 키를 점유하는 모든 슬롯을 본다(그 부분이 맞바뀌거나 비워진다).
         */
        [[nodiscard]] optional<uint32> findConflictingSlot( const ActionBinding& binding, const InputSlot& slot )
        {
            if ( const optional<uint32> rebindSlot = BindingKinds::findRebindSlotIndex( binding._kind ) )
            {
                if ( binding._arrSlot[*rebindSlot] == slot )
                    return *rebindSlot;
                return nullopt;
            }
            const uint32 slotCount = BindingKinds::getConflictSlotCount( binding._kind );
            for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
            {
                if ( binding._arrSlot[slotIndex] == slot )
                    return slotIndex;
            }
            return nullopt;
        }
    } // namespace

    InputMap::InputMap()
        : _pInput{ nullptr }
        , _def{}
        , _listLayerStack{}
        , _listLayerEnable{}
        , _bindingRevision{ 0 }
        , _lastLayerRequestID{ 0 }
        , _actionBuffer{}
        , _nextGeneration{ 1 }
        , _accessibility{}
        , _pAccessibilitySource{ nullptr }
        , _totalElapsedTime{ 0.0f }
        , _lastDeltaSeconds{ 0.0f }
        , _userDevices{}
        , _bSuppressBaseActionOnChord{ SW_TRUE }
        , _bKeyboardFocusIgnored{ SW_FALSE }
        , _bReadsToolKeyboard{ SW_FALSE }
        , _bReadsToolShortcut{ SW_FALSE }
        , _reservedFlags{ 0 }
        , _layerSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InputMap::releaseLayer, this ) }
        , _listPendingDispatch{}
    {
    }

    void InputMap::clear()
    {
        _def = MapDef{}; // 레이어 칸은 남긴다. 넣은 쪽(폰 · 미니게임)이 살아 있고, 다시 읽은 맵의 같은 이름 레이어에 다시 듣는다
        resetFrameState();
    }

    void InputMap::resetFrameState()
    {
        ++_bindingRevision;
        _actionBuffer.clear();
        _totalElapsedTime = 0.0f;
        _lastDeltaSeconds = 0.0f;
    }

    void InputMap::createAction( const hashed_string& action, InputActionValueType valueType )
    {
        if ( action.empty() )
            return;
        getOrCreateAction( hashed_string( action ), valueType );
    }

    ActionBinding InputMap::beginBinding( const hashed_string& action, BindingKind kind, ActionTrigger trigger, const hashed_string& layer )
    {
        SW_ASSERT( layer.empty() == false ); // 레이어는 부르는 쪽이 정한다 — 맵이 채우는 기본 레이어는 없다
        ensureLayer( layer );
        ensureActionListed( action );

        ActionBinding binding{};
        binding._layer            = layer;
        binding._kind             = kind;
        binding._trigger          = trigger;
        binding._cachedLayerIndex = _def._mapLayer.find( layer )->second;
        return binding;
    }

    void InputMap::commitBinding( const hashed_string& action, InputActionValueType valueType, const ActionBinding& binding )
    {
        ActionEntry& entry = getOrCreateAction( action, valueType );
        entry._listBinding.push_back( BindingEntry{ binding, binding, makeBindingState( binding ) } );
        ++_bindingRevision;
    }

    void InputMap::bind( const hashed_string& action, InputSlot slot, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::SingleSlot, trigger, layer );
        binding._arrSlot[0]   = slot;
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bind( const hashed_string& action, Key key, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( key == Key::Unknown )
            return;
        bind( action, InputSlot::fromKey( key ), trigger, layer );
    }

    void InputMap::bind( const hashed_string& action, GamepadButton button, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( button == GamepadButton::Count )
            return;
        bind( action, InputSlot::fromGamepadButton( button ), trigger, layer );
    }

    void InputMap::bind( const hashed_string& action, MouseButton mouse, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( mouse == MouseButton::Count )
            return;
        bind( action, InputSlot::fromMouseButton( mouse ), trigger, layer );
    }

    void InputMap::bindAxis1DComposite( const hashed_string& action, Key negativeKey, Key positiveKey, const hashed_string& layer, ActionTrigger trigger )
    {
        bindAxis1DComposite( action, InputSlot::fromKey( negativeKey ), InputSlot::fromKey( positiveKey ), layer, trigger );
    }

    void InputMap::bindAxis1DComposite( const hashed_string& action, InputSlot negativeSlot, InputSlot positiveSlot, const hashed_string& layer, ActionTrigger trigger )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Axis1DComposite, trigger, layer );
        binding._arrSlot[0]   = negativeSlot;
        binding._arrSlot[1]   = positiveSlot;
        commitBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindVector2D( const hashed_string& action, Key up, Key down, Key left, Key right, float32 deadzone, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Vector2DComposite, ActionTrigger::Down, layer );
        binding._arrSlot[0]   = InputSlot::fromKey( up );
        binding._arrSlot[1]   = InputSlot::fromKey( down );
        binding._arrSlot[2]   = InputSlot::fromKey( left );
        binding._arrSlot[3]   = InputSlot::fromKey( right );
        binding._deadzone     = deadzone;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindGamepadStick2D( const hashed_string& action, GamepadStick stick, optional<float32> deadzone, const hashed_string& layer, uint8 padIndex, float32 outerDeadzone, float32 responseExponent,
                                       float2 axisScale, bool bScaleByDelta, GamepadStickAxis axis )
    {
        if ( action.empty() )
            return;

        ActionBinding binding     = beginBinding( action, BindingKind::GamepadStick2D, ActionTrigger::Down, layer );
        binding._deviceIndex      = padIndex;
        binding._stick            = stick;
        binding._stickAxis        = axis;
        binding._stickDeadzone    = deadzone;
        binding._outerDeadzone    = outerDeadzone;
        binding._responseExponent = responseExponent;
        binding._axisScale        = axisScale;
        binding._bScaleByDelta    = bScaleByDelta;
        commitBinding( action, axis == GamepadStickAxis::Both ? InputActionValueType::Axis2D : InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindMouseDelta( const hashed_string& action, float32 sensitivity, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::MouseDelta2D, ActionTrigger::Down, layer );
        binding._scale        = sensitivity;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindMouseWheel( const hashed_string& action, float32 scale, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::MouseWheel1D, ActionTrigger::Down, layer );
        binding._scale        = scale;
        commitBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMap::bindVirtualJoystick2D( const hashed_string& action, MouseButton activationButton, float32 radius, float32 deadzone, const hashed_string& layer, float32 outerDeadzone )
    {
        if ( action.empty() || activationButton == MouseButton::Count )
            return;

        ActionBinding binding  = beginBinding( action, BindingKind::VirtualJoystick2D, ActionTrigger::Down, layer );
        binding._arrSlot[0]    = InputSlot::fromMouseButton( activationButton );
        binding._deadzone      = deadzone;
        binding._outerDeadzone = outerDeadzone;
        binding._scale         = radius;
        commitBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMap::bindShortcut( const hashed_string& action, Key key, uint8 modifierMask, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() || key == Key::Unknown )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Shortcut, trigger, layer );
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputSlot::fromKey( key );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bindAnyKey( const hashed_string& action, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::AnyKey, ActionTrigger::Pressed, layer );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMap::bindChord( const hashed_string& action, Key modifierKey, Key triggerKey, ActionTrigger trigger, const hashed_string& layer )
    {
        const bool bInvalidChordArguments = action.empty() || modifierKey == Key::Unknown || triggerKey == Key::Unknown;
        if ( bInvalidChordArguments )
            return;

        ActionBinding binding = beginBinding( action, BindingKind::Chord, trigger, layer );
        binding._arrSlot[0]   = InputSlot::fromKey( modifierKey );
        binding._arrSlot[1]   = InputSlot::fromKey( triggerKey );
        commitBinding( action, InputActionValueType::Boolean, binding );
    }

    Subscription InputMap::bindActionCallback( const hashed_string& action, const ActionCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action )._onTriggered.add( callback );
    }

    Subscription InputMap::bindPhaseCallback( const hashed_string& action, ActionPhase phase, const ActionCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action )._onPhase.add( SW_DELEGATE_LAMBDA( PhaseCallbackDelegate, [phase, callback]( ActionPhase currentPhase )
        {
            if ( currentPhase == phase )
                callback();
        } ) );
    }

    Subscription InputMap::bindVector2DCallback( const hashed_string& action, const Vector2DCallbackDelegate& callback )
    {
        if ( action.empty() || callback.isBound() == false )
            return {};
        return getOrCreateAction( action, InputActionValueType::Axis2D )._onVector2D.add( callback );
    }

    void InputMap::registerLayer( const hashed_string& name, int32 priority, bool enabled, bool blockLower, bool alwaysOn )
    {
        ensureLayer( name, priority, enabled, blockLower, alwaysOn );
    }

    void InputMap::setLayerEnabled( const hashed_string& layer, bool enabled )
    {
        LayerDef* pLayer = findLayer( layer );
        if ( pLayer != nullptr )
            pLayer->_bEnabled = enabled ? SW_TRUE : SW_FALSE;
    }

    Subscription InputMap::pushLayer( const hashed_string& layer, bool bBlockLower )
    {
        ensureLayer( layer, 0, false );
        // 막지 않는 칸은 막는 칸 아래에 끼운다 — 막는 칸끼리, 막지 않는 칸끼리는 넣은 순서다.
        size_t at = _listLayerStack.size();
        if ( bBlockLower == false )
        {
            while ( at > 0 && _listLayerStack[at - 1]._bBlockLower )
            {
                --at;
            }
        }
        _listLayerStack.insert( _listLayerStack.begin() + static_cast<ptrdiff_t>( at ), LayerStackEntry{ layer, ++_lastLayerRequestID, bBlockLower } );
        return _layerSubscriptions.issue( _lastLayerRequestID );
    }

    Subscription InputMap::enableLayer( const hashed_string& layer )
    {
        _listLayerEnable.push_back( LayerEnableRequest{ layer, ++_lastLayerRequestID } );
        return _layerSubscriptions.issue( _lastLayerRequestID );
    }

    void InputMap::releaseLayer( uint64 id )
    {
        // 칸이거나 켜기 요청이다 — id 를 함께 쓰므로 한쪽에만 있다.
        (void)VectorUtil::removeIf( _listLayerStack, [id]( const LayerStackEntry& entry )
        { return entry._id == id; } );
        (void)VectorUtil::removeIf( _listLayerEnable, [id]( const LayerEnableRequest& request )
        { return request._id == id; } );
    }

    bool InputMap::isLayerRequested( const LayerDef& layer ) const
    {
        if ( layer._bEnabled == SW_TRUE )
            return true;
        for ( const LayerStackEntry& entry : _listLayerStack )
        {
            if ( entry._name == layer._name )
                return true;
        }
        for ( const LayerEnableRequest& request : _listLayerEnable )
        {
            if ( request._name == layer._name )
                return true;
        }
        return false;
    }

    string_view InputMap::getCurrentTopLayer() const
    {
        if ( _listLayerStack.empty() == false )
            return _listLayerStack.back()._name.view();
        return {};
    }

    void InputMap::collectLayerStack( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        outListLayer.reserve( _listLayerStack.size() );
        for ( const LayerStackEntry& entry : _listLayerStack )
        {
            outListLayer.push_back( entry._name );
        }
    }

    void InputMap::collectEnabledLayers( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._bEnabled == SW_TRUE )
                outListLayer.push_back( def._name );
        }
    }

    void InputMap::enableOnlyLayer( const hashed_string& layer )
    {
        const hashed_string hLayer( layer );
        for ( auto& [name, index] : _def._mapLayer )
        {
            LayerDef& def = _def._listLayerEntry[index];
            if ( def._bAlwaysOn == SW_TRUE )
                continue;
            def._bEnabled = ( name == hLayer ) ? SW_TRUE : SW_FALSE;
        }
    }

    bool InputMap::rebindKey( const hashed_string& action, Key newKey, uint32 bindIndex )
    {
        return rebindSlot( action, InputSlot::fromKey( newKey ), bindIndex );
    }

    bool InputMap::rebindSlot( const hashed_string& action, InputSlot slot, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;

        // 종류는 그대로 두고 그 종류에서 키가 들어가는 슬롯만 바꾼다(`rebindKey` 설명 참고). 단일 키로 바꾸면 수식 키와 축이 사라진다.
        ActionBinding&         binding        = pEntry->_listBinding[bindIndex]._binding;
        const optional<uint32> foundSlotIndex = BindingKinds::findRebindSlotIndex( binding._kind );
        if ( foundSlotIndex.has_value() == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindBindingBindingOne", "rebind: binding %# of '%#' is a '%#' binding - one key cannot replace it (bind it again, or edit its parts)", bindIndex,
                               action.c_str(), BindingKinds::toName( binding._kind ) );
            return false;
        }
        if ( BindingKinds::canHoldSlot( binding._kind, slot ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindSlotWrongDevice", "rebind: '%#' 의 바인딩 %# 은 '%#' 종류라 '%#' 를 담지 못한다 - 바꾸지 않는다", action.c_str(), bindIndex, BindingKinds::toName( binding._kind ),
                               InputSlot::toText( slot ).c_str() );
            return false;
        }
        const uint32 slotIndex = *foundSlotIndex;
        // 맵 읽기와 같은 검사 — 가상 커서가 마우스로 바꾸는 스틱 · 버튼으로는 다시 묶지 않는다(사용자 설정의 키 바인딩도 이 길이다).
        ActionBinding candidate       = binding;
        candidate._arrSlot[slotIndex] = slot;
        if ( reportVirtualCursorConflict( "rebind", action, candidate ) )
            return false;
        binding = candidate;
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::rebindKeyShortcut( const hashed_string& action, uint32 bindIndex, Key key, uint8 modifierMask )
    {
        ActionEntry* pEntry      = findAction( action );
        const bool   bValidChord = key != Key::Unknown && ( modifierMask & ~ModifierKey::All ) == 0;
        const bool   bNoBinding  = pEntry == nullptr || bindIndex >= pEntry->_listBinding.size();
        if ( bNoBinding || bValidChord == false )
            return false;
        ActionBinding& binding        = pEntry->_listBinding[bindIndex]._binding;
        const bool     bKeyboardSlot  = binding._arrSlot[0]._deviceKind == InputDeviceKind::Keyboard;
        const bool     bKeyOrShortcut = binding._kind == BindingKind::SingleSlot || binding._kind == BindingKind::Shortcut;
        if ( bKeyboardSlot == false || bKeyOrShortcut == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindBindingNotKeyboard", "rebind: binding %# of '%#' is not a keyboard key or shortcut - a key with modifiers cannot replace it", bindIndex, action.c_str() );
            return false;
        }
        // 수정 키가 없으면 단일 키, 있으면 단축키다 — 읽기(`<bind modifier>`)와 같은 규칙이라 저장 · 다시 읽기에서 종류가 바뀌지 않는다.
        binding._kind         = modifierMask == ModifierKey::None ? BindingKind::SingleSlot : BindingKind::Shortcut;
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputSlot::fromKey( key );
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::swapKeyShortcut( const hashed_string& action, uint32 bindIndex, const hashed_string& otherAction, Key key, uint8 modifierMask )
    {
        const ActionBinding* pBefore = getBinding( action, bindIndex );
        if ( pBefore == nullptr )
            return false;
        const ActionBinding before         = *pBefore;
        const InputSlot     keySlot        = InputSlot::fromKey( key );
        uint32              otherBindIndex = 0;
        const uint32        otherCount     = getBindingCount( otherAction );
        while ( otherBindIndex < otherCount )
        {
            const ActionBinding* pOther = getBinding( otherAction, otherBindIndex );
            if ( pOther->_arrSlot[0] == keySlot && pOther->_modifierMask == modifierMask )
                break;
            ++otherBindIndex;
        }
        if ( otherBindIndex == otherCount || rebindKeyShortcut( action, bindIndex, key, modifierMask ) == false )
            return false;
        if ( rebindKeyShortcut( otherAction, otherBindIndex, static_cast<Key>( before._arrSlot[0]._controlIndex ), before._modifierMask ) )
            return true;
        (void)rebindKeyShortcut( action, bindIndex, static_cast<Key>( before._arrSlot[0]._controlIndex ), before._modifierMask ); // 방금 있던 조합이다
        return false;
    }

    bool InputMap::findSameLayerInputConflict( const hashed_string& action, uint32 bindIndex, hashed_string& outOtherAction ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return false;
        const uint32 slotCount = BindingKinds::getConflictSlotCount( pBinding->_kind );
        if ( slotCount == 0 )
            return false;
        for ( const hashed_string& otherName : _def._listActionName )
        {
            const ActionEntry* pOther = otherName == action ? nullptr : findAction( otherName );
            if ( pOther == nullptr )
                continue;
            for ( const BindingEntry& otherEntry : pOther->_listBinding )
            {
                const ActionBinding& other      = otherEntry._binding;
                bool                 bSameInput = other._kind == pBinding->_kind && other._layer == pBinding->_layer && other._trigger == pBinding->_trigger &&
                                  other._modifierMask == pBinding->_modifierMask;
                for ( uint32 slotIndex = 0; bSameInput && slotIndex < slotCount; ++slotIndex )
                {
                    bSameInput = other._arrSlot[slotIndex] == pBinding->_arrSlot[slotIndex];
                }
                if ( bSameInput )
                {
                    outOtherAction = otherName;
                    return true;
                }
            }
        }
        return false;
    }

    const ActionBinding* InputMap::getDefaultBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return nullptr;
        return &pEntry->_listBinding[bindIndex]._defaultBinding;
    }

    bool InputMap::isActionRemapped( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return false;
        for ( const BindingEntry& entry : pEntry->_listBinding )
        {
            if ( entry._binding.hasSameDefinition( entry._defaultBinding ) == false )
                return true;
        }
        return false;
    }

    bool InputMap::rebindWithResolution( const hashed_string& action, InputSlot newSlot, ConflictResolution strategy, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;

        // 대상의 어느 슬롯을 바꾸는지는 `rebindSlot` 과 같은 규칙이다(Chord 는 방아쇠, 키 하나로 못 바꾸는 종류는 거절). 늘 0 번에 쓰면
        // Chord 의 수식 키를 덮어쓰고, 겹침도 다른 액션의 0 번 슬롯만 보면 Chord 의 방아쇠나 축의 양의 키와 겹쳐도 알 수 없다.
        const ActionBinding&   target          = pEntry->_listBinding[bindIndex]._binding;
        const optional<uint32> foundTargetSlot = BindingKinds::findRebindSlotIndex( target._kind );
        if ( foundTargetSlot.has_value() == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindBindingBindingOne", "rebind: binding %# of '%#' is a '%#' binding - one key cannot replace it (bind it again, or edit its parts)", bindIndex,
                               action.c_str(), BindingKinds::toName( target._kind ) );
            return false;
        }
        if ( BindingKinds::canHoldSlot( target._kind, newSlot ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindSlotWrongDevice", "rebind: '%#' 의 바인딩 %# 은 '%#' 종류라 '%#' 를 담지 못한다 - 바꾸지 않는다", action.c_str(), bindIndex, BindingKinds::toName( target._kind ),
                               InputSlot::toText( newSlot ).c_str() );
            return false;
        }
        const uint32  targetSlot       = *foundTargetSlot;
        ActionBinding candidate        = target;
        candidate._arrSlot[targetSlot] = newSlot;
        if ( reportVirtualCursorConflict( "rebind", action, candidate ) )
            return false;
        ++_bindingRevision;
        const hashed_string targetLayer = target._layer;

        hashed_string    conflictingAction{};
        uint32           conflictingBindIndex = 0;
        optional<uint32> conflictingSlot{};
        // 겹치는 상대가 여럿이면 어느 것을 바꿀지가 해시 순서에 따라 달라지지 않게 저장 순서(`_listActionName`)로 훑는다.
        for ( const hashed_string& actName : _def._listActionName )
        {
            const ActionEntry* pOther = actName == action ? nullptr : findAction( actName );
            if ( pOther == nullptr )
                continue;
            for ( uint32 bIndex = 0; bIndex < pOther->_listBinding.size(); ++bIndex )
            {
                if ( pOther->_listBinding[bIndex]._binding._layer != targetLayer )
                    continue;
                conflictingSlot = findConflictingSlot( pOther->_listBinding[bIndex]._binding, newSlot );
                if ( conflictingSlot.has_value() )
                {
                    conflictingAction    = actName;
                    conflictingBindIndex = bIndex;
                    break;
                }
            }
            if ( conflictingAction.empty() == false )
                break;
        }

        if ( conflictingAction.empty() == false )
        {
            ActionEntry* pConflictEntry = findAction( conflictingAction );
            if ( strategy == ConflictResolution::Swap && pConflictEntry != nullptr )
            {
                const InputSlot oldSlot  = pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot];
                ActionBinding&  conflict = pConflictEntry->_listBinding[conflictingBindIndex]._binding;
                // 맞바꿀 상대가 키보드만 받는 종류(2D 합성 · 조합 키)면 옛 슬롯이 패드 버튼일 때 그 종류가 담지 못한다.
                if ( BindingKinds::canHoldSlot( conflict._kind, oldSlot ) == false )
                {
                    SW_LOG_WARNING_ID( "InputMap.RebindSwapWrongDevice", "rebind: '%#' 의 '%#' 바인딩은 '%#' 를 담지 못해 '%#' 와 맞바꾸지 않는다", conflictingAction.c_str(),
                                       BindingKinds::toName( conflict._kind ), InputSlot::toText( oldSlot ).c_str(), action.c_str() );
                    return false;
                }
                conflict._arrSlot[*conflictingSlot]                           = oldSlot;
                pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
                reseedBindingState( *pEntry, bindIndex );
                reseedBindingState( *pConflictEntry, conflictingBindIndex );
                return true;
            }
            else if ( strategy == ConflictResolution::Override && pConflictEntry != nullptr )
            {
                // 상대 바인딩을 통째로 지운다. 슬롯만 비우면 `Unknown` 이 저장되어 다음 읽기가 맵 전체를 거절한다(`removeBinding`).
                (void)removeBinding( conflictingAction, conflictingBindIndex );
                pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
                reseedBindingState( *pEntry, bindIndex );
                return true;
            }
            else if ( strategy == ConflictResolution::AddSecondary )
            {
                commitBinding( action, pEntry->_definition._valueType, candidate );
                return true;
            }
        }

        pEntry->_listBinding[bindIndex]._binding._arrSlot[targetSlot] = newSlot;
        reseedBindingState( *pEntry, bindIndex );
        return true;
    }

    bool InputMap::findRebindSlot( const hashed_string& action, uint32 bindIndex, InputSlot& outSlot ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        const ActionBinding&   binding        = pEntry->_listBinding[bindIndex]._binding;
        const optional<uint32> foundSlotIndex = BindingKinds::findRebindSlotIndex( binding._kind );
        if ( foundSlotIndex.has_value() == false )
            return false;
        const uint32 slotIndex = *foundSlotIndex;
        outSlot                = binding._arrSlot[slotIndex];
        return true;
    }

    bool InputMap::findDefaultRebindSlot( const hashed_string& action, uint32 bindIndex, InputSlot& outSlot ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        const ActionBinding&   binding        = pEntry->_listBinding[bindIndex]._defaultBinding;
        const optional<uint32> foundSlotIndex = BindingKinds::findRebindSlotIndex( binding._kind );
        if ( foundSlotIndex.has_value() == false )
            return false;
        const uint32 slotIndex = *foundSlotIndex;
        outSlot                = binding._arrSlot[slotIndex];
        return true;
    }

    hashed_string InputMap::findBindingLayer( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return {};
        return pEntry->_listBinding[bindIndex]._binding._layer;
    }

    bool InputMap::hasBindingConflict( const InputSlot& slot, const hashed_string& layer, string& outConflictingAction ) const
    {
        // 저장 순서로 훑어 알리는 상대가 해시 순서에 따라 바뀌지 않게 한다(`rebindWithResolution` 과 같다).
        for ( const hashed_string& actionName : _def._listActionName )
        {
            const ActionEntry* pEntry = findAction( actionName );
            if ( pEntry == nullptr )
                continue;
            for ( const BindingEntry& bindingEntry : pEntry->_listBinding )
            {
                const ActionBinding& binding = bindingEntry._binding;
                if ( canLayersFireTogether( binding._layer, layer ) == false )
                    continue;

                // 슬롯 수는 테이블에서 가져온다. switch 의 `default:` 로 두면 새 종류를 추가했을 때 충돌 검사가 그 바인딩을
                // 보지 못한 채 지나가고, 같은 키를 두 번 바인딩해도 조용하다.
                const uint32 slotCount = BindingKinds::getConflictSlotCount( binding._kind );

                for ( uint32 slotIndex = 0; slotIndex < slotCount; ++slotIndex )
                {
                    if ( binding._arrSlot[slotIndex] == slot )
                    {
                        outConflictingAction = actionName.c_str();
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool InputMap::resetActionToDefault( const hashed_string& action )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || pEntry->_listBinding.empty() )
            return false;

        for ( BindingEntry& bindingEntry : pEntry->_listBinding )
        {
            bindingEntry._binding = bindingEntry._defaultBinding;
        }
        rebuildBindingStates( *pEntry );
        ++_bindingRevision;
        return true;
    }

    void InputMap::resetAllBindingsToDefault()
    {
        ++_bindingRevision;
        for ( ActionEntry& entry : _def._listActionEntry )
        {
            for ( BindingEntry& bindingEntry : entry._listBinding )
            {
                bindingEntry._binding = bindingEntry._defaultBinding;
            }
            rebuildBindingStates( entry );
        }
    }

    bool InputMap::hasLayer( const hashed_string& layer ) const
    {
        return _def._mapLayer.find( layer ) != _def._mapLayer.end();
    }

    bool InputMap::isLayerEnabled( const hashed_string& layer ) const
    {
        return isLayerActiveInternal( layer );
    }

    bool InputMap::canLayersFireTogether( const hashed_string& layerA, const hashed_string& layerB ) const
    {
        return layerA == layerB || ( isLayerActiveInternal( layerA ) && isLayerActiveInternal( layerB ) );
    }

    InputMapVirtualCursor InputMap::getVirtualCursorStick() const
    {
        if ( _def._virtualCursorStick != InputMapVirtualCursor::Off )
            return _def._virtualCursorStick;
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._virtualCursor != InputMapVirtualCursor::Off && isLayerActiveInternal( def._name ) )
                return def._virtualCursor;
        }
        return InputMapVirtualCursor::Off;
    }

    InputMapVirtualCursor InputMap::findVirtualCursorBeside( const hashed_string& layer ) const
    {
        if ( _def._virtualCursorStick != InputMapVirtualCursor::Off )
            return _def._virtualCursorStick;
        for ( const LayerDef& def : _def._listLayerEntry )
        {
            if ( def._virtualCursor != InputMapVirtualCursor::Off && canLayersFireTogether( def._name, layer ) )
                return def._virtualCursor;
        }
        return InputMapVirtualCursor::Off;
    }

    optional<uint32> InputMap::findActionSourceIndex( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return nullopt;
        return pEntry->_definition._sourceIndex;
    }

    bool InputMap::isActionOverride( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        return pEntry != nullptr && pEntry->_definition._bOverride == SW_TRUE;
    }

    int32 InputMap::getLayerPriority( const hashed_string& layer ) const
    {
        const LayerDef* pLayer = findLayer( layer );
        return pLayer != nullptr ? pLayer->_priority : 0;
    }

    bool InputMap::hasAction( const hashed_string& action ) const
    {
        return _def._mapAction.find( action ) != _def._mapAction.end();
    }

    bool InputMap::hasAllActions( std::initializer_list<const hashed_string*> listAction, string_view ownerName ) const
    {
        bool bAll = true;
        for ( const hashed_string* pAction : listAction )
        {
            bAll = hasActionChecked( *pAction, ownerName ) && bAll;
        }
        return bAll;
    }

    bool InputMap::hasAllActions( const vector<hashed_string>& listAction, size_t expectedCount, string_view ownerName ) const
    {
        bool bAll = true;
        if ( listAction.size() != expectedCount )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.NeedsInputActionsList", "%#: needs %# input actions in the list, has %#", ownerName, static_cast<uint32>( expectedCount ), static_cast<uint32>( listAction.size() ) );
            bAll = false;
        }
        for ( const hashed_string& action : listAction )
        {
            bAll = hasActionChecked( action, ownerName ) && bAll;
        }
        return bAll;
    }

    bool InputMap::hasActionChecked( const hashed_string& action, string_view ownerName ) const
    {
        if ( action.empty() )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.InputActionPROPERTYEmpty", "%#: an input action PROPERTY is empty - set it in the scene", ownerName );
            return false;
        }
        if ( hasAction( action ) == false )
        {
            SW_LOG_ERROR_ID( "InputActionCheck.InputActionNotInput", "%#: input action '%#' is not in the input map", ownerName, action.c_str() );
            return false;
        }
        return true;
    }

    ActionTrigger InputMap::getBindingTrigger( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return ActionTrigger::Pressed;
        return pEntry->_listBinding[bindIndex]._binding._trigger;
    }

    template <class TEdit>
    bool InputMap::editBinding( const hashed_string& action, uint32 bindIndex, TEdit&& edit )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        edit( pEntry->_listBinding[bindIndex]._binding );
        edit( pEntry->_listBinding[bindIndex]._defaultBinding );
        reseedBindingState( *pEntry, bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::setBindingTrigger( const hashed_string& action, uint32 bindIndex, ActionTrigger trigger )
    {
        if ( trigger >= ActionTrigger::Count )
            return false;
        return editBinding( action, bindIndex, [trigger]( ActionBinding& binding )
        { binding._trigger = trigger; } );
    }

    bool InputMap::setBindingTriggerTime( const hashed_string& action, uint32 bindIndex, Duration time )
    {
        const Duration triggerSeconds = ( time > Duration{} ) ? time : Duration{};
        return editBinding( action, bindIndex, [triggerSeconds]( ActionBinding& binding )
        { binding._triggerTime = triggerSeconds; } );
    }

    bool InputMap::setBindingNegate( const hashed_string& action, uint32 bindIndex, bool bNegate )
    {
        return editBinding( action, bindIndex, [bNegate]( ActionBinding& binding )
        { binding._bNegate = bNegate; } );
    }

    bool InputMap::setBindingTapCount( const hashed_string& action, uint32 bindIndex, uint8 tapCount )
    {
        const uint8 clampedCount = ( tapCount < 2 ) ? static_cast<uint8>( 2 ) : tapCount;
        return editBinding( action, bindIndex, [clampedCount]( ActionBinding& binding )
        { binding._tapCount = clampedCount; } );
    }

    bool InputMap::setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer )
    {
        const auto itLayer = _def._mapLayer.find( layer );
        if ( itLayer == _def._mapLayer.end() )
            return false;
        const uint32 layerIndex = itLayer->second;
        return editBinding( action, bindIndex, [&layer, layerIndex]( ActionBinding& binding )
        {
            binding._layer            = layer;
            binding._cachedLayerIndex = layerIndex;
        } );
    }

    bool InputMap::removeBinding( const hashed_string& action, uint32 bindIndex )
    {
        ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return false;
        pEntry->_listBinding.erase( pEntry->_listBinding.begin() + bindIndex );
        ++_bindingRevision;
        return true;
    }

    bool InputMap::removeAction( const hashed_string& action )
    {
        const auto it = _def._mapAction.find( action );
        if ( it == _def._mapAction.end() )
            return false;
        ActionEntry& entry = _def._listActionEntry[it->second];
        // 덮은 액션을 지우면 앞 파일의 정의가 다시 읽힌다 — 저장이 덮던 파일에 지우기로 남긴다. 앞 파일에는 원래 정의가 남아 있다(`_listShadowed`).
        if ( entry._definition._bOverride == SW_TRUE && entry._definition._sourceIndex < _def._listSource.size() )
            _def._listSource[entry._definition._sourceIndex]._listRemove.push_back( action );
        entry._listBinding.clear();
        entry._definition._bOverride = SW_FALSE;
        entry._generation            = ++_nextGeneration;
        _def._mapAction.erase( it );
        (void)VectorUtil::removeSingle( _def._listActionName, action ); // 목록 순서가 저장 순서라 순서를 지키며 지운다
        return true;
    }

    uint32 InputMap::getBindingCount( const hashed_string& action ) const
    {
        const ActionEntry* pEntry = findAction( action );
        return pEntry != nullptr ? static_cast<uint32>( pEntry->_listBinding.size() ) : 0;
    }

    const ActionBinding* InputMap::getBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr || bindIndex >= pEntry->_listBinding.size() )
            return nullptr;
        return &pEntry->_listBinding[bindIndex]._binding;
    }

    const ActionBinding* InputMap::findFirstBinding( const hashed_string& action, bool ( ActionBinding::*pAccept )() const, optional<InputDeviceKind> device ) const
    {
        const ActionEntry* pEntry = findAction( action );
        if ( pEntry == nullptr )
            return nullptr;
        for ( const BindingEntry& entry : pEntry->_listBinding )
        {
            const bool bDeviceMatches = device.has_value() == false || entry._binding.getDeviceKind() == *device;
            if ( ( entry._binding.*pAccept )() && bDeviceMatches )
                return &entry._binding;
        }
        return nullptr;
    }

    void InputMap::collectBindings( const ActionEntry& entry, vector<ActionBinding>& outListBinding )
    {
        outListBinding.clear();
        outListBinding.reserve( entry._listBinding.size() );
        for ( const BindingEntry& bindingEntry : entry._listBinding )
        {
            outListBinding.push_back( bindingEntry._binding );
        }
    }

    uint32 InputMap::applyUserBindings( const InputMap& source, string_view sourceName )
    {
        uint32                skippedCount = 0;
        vector<ActionBinding> listCandidate;
        for ( const hashed_string& action : source._def._listActionName )
        {
            const ActionEntry* pRead  = source.findAction( action );
            ActionEntry*       pEntry = findAction( action );
            // 바인딩 번호로 기본 바인딩과 짝지으므로 수가 같아야 한다. 에셋에서 바인딩을 더하거나 지웠으면 그 액션의 재배치는 낡았다.
            const bool bSameShape = pRead != nullptr && pEntry != nullptr && pEntry->_definition._valueType == pRead->_definition._valueType &&
                                    pEntry->_listBinding.size() == pRead->_listBinding.size();
            if ( bSameShape == false )
            {
                SW_LOG_WARNING_ID( "InputMap.UserBindingsStale", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없거나 값 종류 · 바인딩 수가 다르다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                   action.c_str() );
                ++skippedCount;
                continue;
            }
            collectBindings( *pRead, listCandidate );
            bool bUsable = true;
            for ( ActionBinding& candidate : listCandidate )
            {
                // 레이어 번호는 읽은 쪽 맵의 것이다. 이 맵의 번호로 다시 정한다.
                const auto itLayer = _def._mapLayer.find( candidate._layer );
                if ( itLayer == _def._mapLayer.end() )
                {
                    SW_LOG_WARNING_ID( "InputMap.UserBindingsUnknownLayer", "사용자 바인딩 '%#': 액션 '%#' 이 맵에 없는 레이어 '%#' 를 적었다 - 그 액션은 기본 바인딩으로 둔다", sourceName,
                                       action.c_str(), candidate._layer.c_str() );
                    bUsable = false;
                    break;
                }
                candidate._cachedLayerIndex = itLayer->second;
                if ( reportVirtualCursorConflict( sourceName, action, candidate ) )
                {
                    bUsable = false;
                    break;
                }
            }
            if ( bUsable == false )
            {
                ++skippedCount;
                continue;
            }
            for ( size_t bindIndex = 0; bindIndex < listCandidate.size(); ++bindIndex )
            {
                pEntry->_listBinding[bindIndex]._binding = listCandidate[bindIndex];
            }
            rebuildBindingStates( *pEntry );
            ++_bindingRevision;
        }
        return skippedCount;
    }

    void InputMap::ensureActionListed( const hashed_string& action )
    {
        for ( const hashed_string& name : _def._listActionName )
        {
            if ( name == action )
                return;
        }
        _def._listActionName.push_back( action );
    }

    LayerDef& InputMap::ensureLayer( const hashed_string& name, int32 priority, bool enabled, bool blockLower, bool alwaysOn )
    {
        auto it = _def._mapLayer.find( name );
        if ( it != _def._mapLayer.end() )
            return _def._listLayerEntry[it->second];

        LayerDef def{};
        def._name        = name;
        def._priority    = priority;
        def._bEnabled    = enabled ? SW_TRUE : SW_FALSE;
        def._bBlockLower = blockLower ? SW_TRUE : SW_FALSE;
        def._bAlwaysOn   = alwaysOn ? SW_TRUE : SW_FALSE;
        def._sourceIndex = _def._currentSourceIndex;

        _def._listLayerName.push_back( def._name );
        const uint32 index = static_cast<uint32>( _def._listLayerEntry.size() );
        _def._listLayerEntry.push_back( def );
        _def._mapLayer.emplace( name, index );
        return _def._listLayerEntry[index];
    }

    InputMap::ActionEntry& InputMap::getOrCreateAction( const hashed_string& action, InputActionValueType valueType )
    {
        ensureActionListed( action );
        auto it = _def._mapAction.find( action );
        if ( it == _def._mapAction.end() )
        {
            const uint32 index = static_cast<uint32>( _def._listActionEntry.size() );

            ActionEntry entry{};
            entry._definition._valueType   = valueType;
            entry._handleIndex             = index;
            entry._generation              = ++_nextGeneration;
            entry._definition._sourceIndex = _def._currentSourceIndex;
            _def._listActionEntry.push_back( std::move( entry ) );
            _def._mapAction.emplace( action, index );
            return _def._listActionEntry[index];
        }

        ActionEntry& entry = _def._listActionEntry[it->second];
        if ( entry._definition._valueType == InputActionValueType::Boolean && valueType != InputActionValueType::Boolean )
            entry._definition._valueType = valueType;
        return entry;
    }

    LayerDef* InputMap::findLayer( const hashed_string& name )
    {
        auto it = _def._mapLayer.find( name );
        return it != _def._mapLayer.end() ? &_def._listLayerEntry[it->second] : nullptr;
    }

    const LayerDef* InputMap::findLayer( const hashed_string& name ) const
    {
        auto it = _def._mapLayer.find( name );
        return it != _def._mapLayer.end() ? &_def._listLayerEntry[it->second] : nullptr;
    }

    InputMap::ActionEntry* InputMap::findAction( const hashed_string& action )
    {
        auto it = _def._mapAction.find( action );
        return it != _def._mapAction.end() ? &_def._listActionEntry[it->second] : nullptr;
    }

    const InputMap::ActionEntry* InputMap::findAction( const hashed_string& action ) const
    {
        auto it = _def._mapAction.find( action );
        return it != _def._mapAction.end() ? &_def._listActionEntry[it->second] : nullptr;
    }
} // namespace sw

namespace sw
{
    InputActionBuffer::InputActionBuffer()
        : _listBufferedAction{}
        , _listCommandHistory{}
        , _elapsedSeconds{ 0.0f }
    {
    }

    void InputActionBuffer::clear()
    {
        _elapsedSeconds = 0.0f;
        _listBufferedAction.clear();
        _listCommandHistory.clear();
    }

    void InputActionBuffer::update( float32 deltaSeconds )
    {
        _elapsedSeconds += deltaSeconds;
        for ( BufferedActionItem& item : _listBufferedAction )
        {
            (void)item._expiry.update( RealSeconds{ deltaSeconds } ); // 지우기는 앞에서부터라 끝남은 아래 isActive 로 본다
        }
        while ( _listBufferedAction.empty() == false && _listBufferedAction.front()._expiry.isActive() == false )
        {
            _listBufferedAction.popFront();
        }
        while ( _listCommandHistory.empty() == false && ( _elapsedSeconds - _listCommandHistory.front()._timestamp ) > kHistorySeconds.toSecondsFloat32() )
        {
            _listCommandHistory.popFront();
        }
    }

    void InputActionBuffer::recordTriggered( const hashed_string& action )
    {
        CommandHistoryEntry entry;
        entry._action    = action;
        entry._timestamp = _elapsedSeconds;
        _listCommandHistory.push( entry );
    }

    void InputActionBuffer::bufferAction( const hashed_string& action, Duration expiration )
    {
        if ( action.empty() )
            return;

        BufferedActionItem item;
        item._action = action;
        item._expiry.start( expiration );
        _listBufferedAction.push( item );
    }

    bool InputActionBuffer::consumeBufferedAction( const hashed_string& action )
    {
        for ( BufferedActionItem& item : _listBufferedAction )
        {
            if ( item._action == action && item._expiry.isActive() )
            {
                item._expiry.clear();
                return true;
            }
        }
        return false;
    }

    bool InputActionBuffer::wasCommandSequenceTriggered( const vector<hashed_string>& listSequence, Duration maxWindow ) const
    {
        if ( listSequence.empty() || _listCommandHistory.size() < listSequence.size() )
            return false;

        const float32 maxWindowSeconds = maxWindow.toSecondsFloat32(); // 이력 시각은 누적기와 같은 float

        const size_t seqCount   = listSequence.size();
        size_t       matchIndex = seqCount;
        float32      lastTime   = 0.0f;

        for ( int32 index = static_cast<int32>( _listCommandHistory.size() ) - 1; index >= 0; --index )
        {
            const CommandHistoryEntry& historyEntry = _listCommandHistory[static_cast<uint32>( index )];

            if ( matchIndex == seqCount )
            {
                if ( historyEntry._action == listSequence[seqCount - 1] )
                {
                    lastTime = historyEntry._timestamp;
                    --matchIndex;
                    if ( matchIndex == 0 )
                        return true;
                }
            }
            else
            {
                if ( ( lastTime - historyEntry._timestamp ) > maxWindowSeconds )
                    return false;

                if ( historyEntry._action == listSequence[matchIndex - 1] )
                {
                    --matchIndex;
                    if ( matchIndex == 0 )
                        return true;
                }
            }
        }
        return matchIndex == 0;
    }

    bool InputActionBuffer::wasCommandPatternTriggered( const hashed_string& pattern, Duration maxWindow ) const
    {
        string_view patternText = pattern.view();
        if ( patternText.empty() || _listCommandHistory.empty() )
            return false;

        vector<hashed_string> listExpected;
        string                actionToken;

        for ( size_t index = 0; index < patternText.size(); ++index )
        {
            const utf8 character = patternText[index];
            if ( character == '2' )
                listExpected.push_back( "Down" );
            else if ( character == '3' )
                listExpected.push_back( "DownRight" );
            else if ( character == '6' )
                listExpected.push_back( "Right" );
            else if ( character == '4' )
                listExpected.push_back( "Left" );
            else if ( character == '1' )
                listExpected.push_back( "DownLeft" );
            else if ( character == '7' )
                listExpected.push_back( "UpLeft" );
            else if ( character == '8' )
                listExpected.push_back( "Up" );
            else if ( character == '9' )
                listExpected.push_back( "UpRight" );
            else
                actionToken.push_back( character );
        }

        if ( actionToken.empty() == false )
            listExpected.push_back( hashed_string( actionToken ) );

        if ( listExpected.empty() )
            return false;

        return wasCommandSequenceTriggered( listExpected, maxWindow );
    }
} // namespace sw

// InputAccessibilitySettings — 플레이어마다의 입력 설정(토글 액션 목록).

namespace sw
{
    InputAccessibilitySettings::InputAccessibilitySettings()
        : _mouseSensitivity{ 1.0f, 1.0f }
        , _gamepadSensitivity{ 1.0f, 1.0f }
        , _stickDeadzoneOverride{ -1.0f }
        , _deadzoneShape{ DeadzoneShape::Radial }
        , _digitalNormalization{ DigitalNormalization::Circular }
        , _bInvertX{ SW_FALSE }
        , _bInvertY{ SW_FALSE }
        , _listToggleAction{}
    {
    }

    void InputAccessibilitySettings::setToggleAction( const hashed_string& action, bool bToggle )
    {
        if ( action.empty() )
            return;
        if ( bToggle == false )
        {
            (void)VectorUtil::removeSingle( _listToggleAction, action ); // 없으면 지울 것이 없다
            return;
        }
        VectorUtil::addUnique( _listToggleAction, action );
    }

    bool InputAccessibilitySettings::isToggleAction( const hashed_string& action ) const
    {
        return VectorUtil::contains( _listToggleAction, action );
    }
} // namespace sw
