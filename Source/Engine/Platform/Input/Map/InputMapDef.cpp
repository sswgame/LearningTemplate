#include "pch.h"

#include "Engine/Platform/Input/Map/InputMapDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMapParams.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/Virtual/VirtualCursor.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

/**
 * @file InputMapDef.cpp
 * @brief 입력 맵 정의의 편집 · 조회, `<InputMap>` 의 읽기 · 쓰기, 겹침 검사와 레이어 스택을 구현합니다.
 * @details `<action>` 원소 하나의 읽기 · 쓰기는 사용자 바인딩과 함께 쓰는 `InputMapXML`(InputRemapSerializer.cpp, 스키마 InputMapParams.h)이다.
 */

namespace sw
{
    /**
     * @brief `<InputMap>` 루트입니다. 묶음의 어느 파일이든 적을 수 있고, 두 파일이 함께 적으면 읽기가 거절한다(`InputMap::loadSources`).
     * @details 시간 · 거리 문턱은 맵 파일의 칸이 아니다(언리얼 `UInputSettings` 자리). 액션의 레이어도 맵 전체 기본값 없이 액션 · 바인딩 · `<layer>` 묶음이 적는다.
     *          두 값을 맵 칸으로 두면 묶음에서 어느 파일의 값이 이기는지가 파일 차례로 정해졌다. 적으면 모르는 속성이라 읽기 오류다.
     */
    REFLECT()
    struct InputMapRootParams
    {
        REFLECT_BODY();

        /**
         * @brief 맵 전체가 켜는 패드 가상 커서의 스틱입니다(`<InputMap virtualCursor="Right">`). `<layer virtualCursor="Left">` 은 그 레이어가 발화하는 동안이고, 적지 않으면 끕니다.
         * @details 명령형 게임(RTS · 도시 건설)이 패드만으로 커서를 쓰게 한다. 맵을 들고 있는 `InputSubsystem` 가 매 프레임 이 값대로 켜고 끈다 —
         *          게임 코드가 켜고 끄지 않으므로 서비스가 묶이는 시점 · 오브젝트 시작 순서에 기대지 않는다.
         *          가상 커서는 그 스틱과 패드 A · B 를 마우스 이동 · 왼쪽 · 오른쪽 버튼으로 바꾸므로, 맵이 같은 스틱 · 버튼을 액션에 따로 묶으면
         *          한 입력이 두 입력이 된다. 그래서 읽기가 그런 바인딩을 오류로 거절한다(`loadFromAsset`). 레이어에 적은 커서는 그 레이어와 함께 발화하는 바인딩만 본다 —
         *          허브 게임 하나에서 명령형 미니게임만 커서를 켠다(유니티 가상 마우스가 UI 모드에서만 도는 자리).
         */
        PROPERTY()
        optional<GamepadStick> _virtualCursor{ nullopt };
    };

    /** @brief `<layers><layer>` 와 액션을 묶는 `<layer>` 입니다. */
    REFLECT()
    struct InputMapLayerParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY()
        bool _bEnabled{ SW_TRUE };
        PROPERTY()
        bool _bBlockLower{ false };
        PROPERTY()
        bool _bAlwaysOn{ false };
        PROPERTY()
        optional<GamepadStick> _virtualCursor{ nullopt };
    };

    /** @brief 묶음의 차이 파일이 앞 파일의 액션을 지우는 `<remove>` 입니다. 바꾸기는 `<override>` 이고 칸은 `<action>` 과 같다(`InputMapActionParams`). */
    REFLECT()
    struct InputMapRemoveParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    namespace
    {
        struct InputMapDefInternal
        {
            /** @brief `bind*` 가 채울 빈 바인딩입니다. */
            static ActionBinding makeBinding( BindingType type, ActionTrigger trigger, const hashed_string& layer )
            {
                SW_ASSERT( layer.empty() == false ); // 레이어는 부르는 쪽이 정한다 — 맵이 채우는 기본 레이어는 없다
                ActionBinding binding{};
                binding._layer   = layer;
                binding._type    = type;
                binding._trigger = trigger;
                return binding;
            }

            /** @brief 바인딩에서 키 하나로 다시 잡는 슬롯을 읽습니다. 그런 슬롯이 없는 종류면 false 입니다. */
            [[nodiscard]] static bool readRebindSlot( const ActionBinding& binding, InputKey& outSlot )
            {
                const optional<uint32> foundSlotIndex = BindingTypes::findRebindSlotIndex( binding._type );
                if ( foundSlotIndex.has_value() == false )
                    return false;
                outSlot = binding._arrSlot[*foundSlotIndex];
                return true;
            }

            static void logSameLayerConflict( string_view sourceName, const hashed_string& action, const hashed_string& other, const hashed_string& layer )
            {
                SW_LOG_ERROR_ID( "InputMap.InputMapActionUsesSame", "InputMap %#: action '%#' uses the same input as '%#' in layer '%#' - one press would fire both", sourceName, action.c_str(), other.c_str(),
                                 layer.c_str() );
            }

            /** @brief @p virtualCursor 가 켜져 있을 때 바인딩 하나가 한 입력을 두 입력으로 만드는지 보고, 그러면 알리고 true 를 반환합니다. 끔이면 false 입니다. */
            [[nodiscard]] static bool reportCursorBinding( optional<GamepadStick> virtualCursor, string_view sourceName, const hashed_string& action, const ActionBinding& binding )
            {
                if ( virtualCursor == nullopt )
                    return false;
                using Cursor                     = VirtualCursorSettings;
                const InputKey arrCursorButton[] = { InputKey::fromGamepadButton( Cursor::kPrimaryButton, Cursor::kPadIndex ),
                                                     InputKey::fromGamepadButton( Cursor::kSecondaryButton, Cursor::kPadIndex ) };
                const bool     bCursorStick      = binding._type == BindingType::GamepadStick2D && virtualCursor == binding._stick && binding._deviceIndex == Cursor::kPadIndex;
                bool           bCursorButton     = false;
                for ( const InputKey& slot : binding._arrSlot )
                {
                    for ( const InputKey& button : arrCursorButton )
                    {
                        bCursorButton = bCursorButton || slot == button;
                    }
                }
                if ( bCursorStick == false && bCursorButton == false )
                    return false;
                SW_LOG_ERROR_ID( "InputMap.InputMapActionBindsVirtual", "InputMap %#: action '%#' binds the %# the virtual cursor (%#) turns into the mouse - one press would fire twice; bind the mouse only",
                                 sourceName, action.c_str(), bCursorStick ? "stick" : "gamepad button", EnumNameCache::getEnumName( *virtualCursor ) );
                return true;
            }

            /** @brief 레이어 하나를 `<layer>` 원소로 씁니다. */
            static void writeLayer( const XMLNode& layersNode, const LayerDef& layer )
            {
                InputMapLayerParams params;
                params._name          = layer._name;
                params._priority      = layer._priority;
                params._bEnabled      = layer._bEnabled != SW_FALSE;
                params._bBlockLower   = layer._bBlockLower != SW_FALSE;
                params._bAlwaysOn     = layer._bAlwaysOn != SW_FALSE;
                params._virtualCursor = layer._virtualCursor;
                XMLFields::writeProperties( layersNode.appendChild( "layer" ), params );
            }

            [[nodiscard]] static bool saveDocument( XMLDocument& doc, const AbsolutePath& absPath )
            {
                if ( DataDocumentUtil::saveCompleteToFile( doc, absPath ) )
                    return true;
                SW_LOG_ERROR_ID( "InputMap.CouldNotWriteInputMap", "Could not write InputMap %#", absPath.str() );
                return false;
            }
        };
    } // namespace

    InputMapLayerStack::InputMapLayerStack()
        : _listEntry{}
        , _listEnableRequest{}
        , _lastRequestID{ 0 }
        , _requestTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &InputMapLayerStack::releaseRequest, this ) }
    {
    }

    Subscription InputMapLayerStack::push( const hashed_string& layer, bool bBlockLower )
    {
        // 막지 않는 칸은 막는 칸 아래에 끼운다 — 막는 칸끼리, 막지 않는 칸끼리는 넣은 순서다.
        size_t at = _listEntry.size();
        if ( bBlockLower == false )
        {
            while ( at > 0 && _listEntry[at - 1]._bBlockLower )
            {
                --at;
            }
        }
        _listEntry.insert( _listEntry.begin() + static_cast<ptrdiff_t>( at ), StackEntry{ layer, ++_lastRequestID, bBlockLower } );
        return _requestTarget.makeSubscription( _lastRequestID );
    }

    Subscription InputMapLayerStack::enable( const hashed_string& layer )
    {
        _listEnableRequest.push_back( EnableRequest{ layer, ++_lastRequestID } );
        return _requestTarget.makeSubscription( _lastRequestID );
    }

    string_view InputMapLayerStack::getTopLayer() const
    {
        if ( _listEntry.empty() == false )
            return _listEntry.back()._name.view();
        return {};
    }

    void InputMapLayerStack::collectLayers( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        outListLayer.reserve( _listEntry.size() );
        for ( const StackEntry& entry : _listEntry )
        {
            outListLayer.push_back( entry._name );
        }
    }

    void InputMapLayerStack::collectRequestIDs( vector<uint64>& outListRequestID ) const
    {
        outListRequestID.clear();
        outListRequestID.reserve( _listEntry.size() );
        for ( const StackEntry& entry : _listEntry )
        {
            outListRequestID.push_back( entry._id );
        }
    }

    bool InputMapLayerStack::isLayerActive( const LayerDef& layer, const InputMapDef& def ) const
    {
        if ( isLayerRequested( layer ) == false )
            return false;
        if ( layer._bAlwaysOn == SW_TRUE || _listEntry.empty() )
            return true;
        for ( auto it = _listEntry.rbegin(); it != _listEntry.rend(); ++it )
        {
            if ( it->_name == layer._name )
                return true;
            const LayerDef* pUpperLayer  = def.findLayer( it->_name );
            const bool      bLayerBlocks = pUpperLayer != nullptr && pUpperLayer->_bBlockLower == SW_TRUE;
            if ( it->_bBlockLower || bLayerBlocks )
                return false;
        }
        return false;
    }

    bool InputMapLayerStack::isLayerActive( const hashed_string& layer, const InputMapDef& def ) const
    {
        const LayerDef* pLayer = def.findLayer( layer );
        return pLayer != nullptr && isLayerActive( *pLayer, def );
    }

    bool InputMapLayerStack::canLayersFireTogether( const hashed_string& layerA, const hashed_string& layerB, const InputMapDef& def ) const
    {
        return layerA == layerB || ( isLayerActive( layerA, def ) && isLayerActive( layerB, def ) );
    }

    bool InputMapLayerStack::isLayerRequested( const LayerDef& layer ) const
    {
        if ( layer._bEnabled == SW_TRUE )
            return true;
        return VectorUtil::containsBy<&StackEntry::_name>( _listEntry, layer._name ) || VectorUtil::containsBy<&EnableRequest::_name>( _listEnableRequest, layer._name );
    }

    void InputMapLayerStack::releaseRequest( uint64 id )
    {
        // 칸이거나 켜기 요청이다 — id 를 함께 쓰므로 한쪽에만 있다.
        (void)VectorUtil::removeIf( _listEntry, [id]( const StackEntry& entry )
        { return entry._id == id; } );
        (void)VectorUtil::removeIf( _listEnableRequest, [id]( const EnableRequest& request )
        { return request._id == id; } );
    }

    vector<ActionBinding> InputMapDef::ActionDef::makeCurrentBindings() const
    {
        vector<ActionBinding> listBinding;
        listBinding.reserve( _listBinding.size() );
        for ( const BindingDef& bindingDef : _listBinding )
        {
            listBinding.push_back( bindingDef._binding );
        }
        return listBinding;
    }

    InputMapDef::InputMapDef()
        : _mapAction{}
        , _mapLayer{}
        , _listAction{}
        , _listLayer{}
        , _listActionName{}
        , _listSource{}
        , _currentSourceIndex{ 0 }
        , _revision{ 0 }
        , _virtualCursorStick{ nullopt }
    {
    }

    // ------------------------------------------------------------------------------
    // 파일 읽기
    // ------------------------------------------------------------------------------
    bool InputMapDef::appendFromAsset( const AssetID& assetID )
    {
        XMLDocument     doc;
        AssetReadOrigin origin;
        if ( DataDocumentUtil::loadAsset( doc, assetID, &origin ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.FailedLoadInputMap", "Failed to load InputMap %#", assetID.view() );
            return false;
        }
        return appendDocument( doc, assetID.view(), origin.toString() );
    }

    bool InputMapDef::appendFromDetachedText( string_view xmlText, string_view sourceAssetPath )
    {
        XMLDocument doc;
        if ( doc.parse( xmlText, sourceAssetPath ) == false )
        {
            SW_LOG_WARNING_ID( "InputMap.FailedLoadInputMap", "Failed to load InputMap %#", sourceAssetPath );
            return false;
        }
        return appendDocument( doc, sourceAssetPath, sourceAssetPath );
    }

    bool InputMapDef::appendDocument( const XMLDocument& doc, string_view relativePath, string_view absPath )
    {
        const XMLNode root = doc.getRoot( "InputMap" );
        if ( root.isValid() == false )
        {
            SW_LOG_WARNING_ID( "InputMap.MissingInputMap", "Missing <InputMap> in %#", absPath );
            return false;
        }
        // 빈 정의에 읽는 것이 묶음의 첫 파일(또는 홀로 읽는 맵)이다.
        const bool bAppend = _listSource.empty() == false || _listAction.empty() == false || _listLayer.empty() == false;
        // 맵 값 · 레이어 · 액션 읽기의 판정은 문맥 하나에 적고 셋을 읽은 자리에서 낸다.
        ValidationContext context( absPath );
        bool              bVirtualCursorWritten = false;
        if ( readMapSettings( root, context, bVirtualCursorWritten ) == false )
        {
            (void)context.report();
            return false;
        }
        // 이 파일의 레이어 · 액션이 이 번호를 받는다.
        _listSource.emplace_back( relativePath, bVirtualCursorWritten );
        _currentSourceIndex = static_cast<uint32>( _listSource.size() - 1 );

        bool bValid = true;
        readLayerDefinitions( root, context, bAppend, bValid );
        readActionDefinitions( root, context, bAppend, bValid );
        (void)context.report();
        if ( bValid == false )
            SW_LOG_ERROR_ID( "InputMap.InputMapInvalidAttributeValues", "InputMap %# has invalid attribute values (listed above)", absPath );
        return bValid;
    }

    // ------------------------------------------------------------------------------
    // 바인딩 더하기
    // ------------------------------------------------------------------------------
    void InputMapDef::bind( const hashed_string& action, InputKey slot, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::SingleSlot, trigger, layer );
        binding._arrSlot[0]   = slot;
        addBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMapDef::bind( const hashed_string& action, Key key, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( key == Key::Unknown )
            return;
        bind( action, InputKey::fromKey( key ), trigger, layer );
    }

    void InputMapDef::bindAxis1DComposite( const hashed_string& action, InputKey negativeSlot, InputKey positiveSlot, const hashed_string& layer, ActionTrigger trigger )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::Axis1DComposite, trigger, layer );
        binding._arrSlot[0]   = negativeSlot;
        binding._arrSlot[1]   = positiveSlot;
        addBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMapDef::bindVector2D( const hashed_string& action, Key up, Key down, Key left, Key right, float32 deadzone, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::Vector2DComposite, ActionTrigger::Down, layer );
        binding._arrSlot[0]   = InputKey::fromKey( up );
        binding._arrSlot[1]   = InputKey::fromKey( down );
        binding._arrSlot[2]   = InputKey::fromKey( left );
        binding._arrSlot[3]   = InputKey::fromKey( right );
        binding._deadzone     = deadzone;
        addBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMapDef::bindGamepadStick2D( const hashed_string& action, GamepadStick stick, optional<float32> deadzone, const hashed_string& layer, uint8 padIndex, float32 outerDeadzone, float32 responseExponent,
                                          float2 axisScale, bool bScaleByDelta, GamepadStickAxis axis )
    {
        if ( action.empty() )
            return;

        ActionBinding binding     = InputMapDefInternal::makeBinding( BindingType::GamepadStick2D, ActionTrigger::Down, layer );
        binding._deviceIndex      = padIndex;
        binding._stick            = stick;
        binding._stickAxis        = axis;
        binding._stickDeadzone    = deadzone;
        binding._outerDeadzone    = outerDeadzone;
        binding._responseExponent = responseExponent;
        binding._axisScale        = axisScale;
        binding._bScaleByDelta    = bScaleByDelta;
        addBinding( action, axis == GamepadStickAxis::Both ? InputActionValueType::Axis2D : InputActionValueType::Axis1D, binding );
    }

    void InputMapDef::bindMouseDelta( const hashed_string& action, float32 sensitivity, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::MouseDelta2D, ActionTrigger::Down, layer );
        binding._scale        = sensitivity;
        addBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMapDef::bindGamepadGyro( const hashed_string& action, float32 scale, float32 deadzone, const hashed_string& holdAction, const hashed_string& layer, uint8 padIndex )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::GamepadGyro2D, ActionTrigger::Down, layer );
        binding._scale        = scale;
        binding._deadzone     = deadzone;
        binding._deviceIndex  = padIndex;
        binding._holdAction   = holdAction;
        addBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMapDef::bindMouseWheel( const hashed_string& action, float32 scale, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::MouseWheel1D, ActionTrigger::Down, layer );
        binding._scale        = scale;
        addBinding( action, InputActionValueType::Axis1D, binding );
    }

    void InputMapDef::bindVirtualJoystick2D( const hashed_string& action, MouseButton activationButton, float32 radius, float32 deadzone, const hashed_string& layer, float32 outerDeadzone )
    {
        if ( action.empty() || activationButton == MouseButton::Count )
            return;

        SW_ASSERT( radius > 0.0f ); // 반경은 바인딩이 정한다(파일은 `Min = 1.0`)
        ActionBinding binding  = InputMapDefInternal::makeBinding( BindingType::VirtualJoystick2D, ActionTrigger::Down, layer );
        binding._arrSlot[0]    = InputKey::fromMouseButton( activationButton );
        binding._deadzone      = deadzone;
        binding._outerDeadzone = outerDeadzone;
        binding._scale         = radius;
        addBinding( action, InputActionValueType::Axis2D, binding );
    }

    void InputMapDef::bindShortcut( const hashed_string& action, Key key, ModifierKey modifierMask, ActionTrigger trigger, const hashed_string& layer )
    {
        if ( action.empty() || key == Key::Unknown )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::Shortcut, trigger, layer );
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputKey::fromKey( key );
        addBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMapDef::bindAnyKey( const hashed_string& action, const hashed_string& layer )
    {
        if ( action.empty() )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::AnyKey, ActionTrigger::Pressed, layer );
        addBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMapDef::bindChord( const hashed_string& action, Key modifierKey, Key triggerKey, ActionTrigger trigger, const hashed_string& layer )
    {
        const bool bInvalidChordArguments = action.empty() || modifierKey == Key::Unknown || triggerKey == Key::Unknown;
        if ( bInvalidChordArguments )
            return;

        ActionBinding binding = InputMapDefInternal::makeBinding( BindingType::Chord, trigger, layer );
        binding._arrSlot[0]   = InputKey::fromKey( modifierKey );
        binding._arrSlot[1]   = InputKey::fromKey( triggerKey );
        addBinding( action, InputActionValueType::Boolean, binding );
    }

    void InputMapDef::createAction( const hashed_string& action, InputActionValueType valueType )
    {
        if ( action.empty() )
            return;
        getOrCreateAction( action, valueType );
    }

    void InputMapDef::addBinding( const hashed_string& action, InputActionValueType valueType, const ActionBinding& binding )
    {
        referenceLayer( binding._layer );
        BindingDef bindingDef{ binding, binding, ++_revision };
        bindingDef._binding._cachedLayerIndex        = _mapLayer.find( binding._layer )->second;
        bindingDef._defaultBinding._cachedLayerIndex = bindingDef._binding._cachedLayerIndex;
        getOrCreateAction( action, valueType )._listBinding.push_back( bindingDef );
    }

    // ------------------------------------------------------------------------------
    // 바인딩 고치기 · 지우기
    // ------------------------------------------------------------------------------
    template <class TEdit>
    bool InputMapDef::editBinding( const hashed_string& action, uint32 bindIndex, TEdit&& edit )
    {
        BindingDef* pBinding = editBindingDef( action, bindIndex );
        if ( pBinding == nullptr )
            return false;
        edit( pBinding->_binding );
        edit( pBinding->_defaultBinding );
        pBinding->_revision = ++_revision;
        return true;
    }

    bool InputMapDef::setBindingTrigger( const hashed_string& action, uint32 bindIndex, ActionTrigger trigger )
    {
        if ( trigger >= ActionTrigger::Count )
            return false;
        return editBinding( action, bindIndex, [trigger]( ActionBinding& binding )
        { binding._trigger = trigger; } );
    }

    bool InputMapDef::setBindingTriggerTime( const hashed_string& action, uint32 bindIndex, Duration time )
    {
        const Duration triggerSeconds = ( time > Duration{} ) ? time : Duration{};
        return editBinding( action, bindIndex, [triggerSeconds]( ActionBinding& binding )
        { binding._triggerTime = triggerSeconds; } );
    }

    bool InputMapDef::setBindingNegate( const hashed_string& action, uint32 bindIndex, bool bNegate )
    {
        return editBinding( action, bindIndex, [bNegate]( ActionBinding& binding )
        { binding._bNegate = bNegate; } );
    }

    bool InputMapDef::setBindingTapCount( const hashed_string& action, uint32 bindIndex, uint8 tapCount )
    {
        const uint8 clampedCount = ( tapCount < 2 ) ? static_cast<uint8>( 2 ) : tapCount;
        return editBinding( action, bindIndex, [clampedCount]( ActionBinding& binding )
        { binding._tapCount = clampedCount; } );
    }

    bool InputMapDef::setBindingName( const hashed_string& action, uint32 bindIndex, const hashed_string& name )
    {
        const optional<uint32> namedIndex = findBindingIndex( action, name );
        if ( namedIndex.has_value() && *namedIndex != bindIndex )
            return false;
        return editBinding( action, bindIndex, [&name]( ActionBinding& binding )
        { binding._name = name; } );
    }

    bool InputMapDef::setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer )
    {
        const auto itLayer = _mapLayer.find( layer );
        if ( itLayer == _mapLayer.end() )
            return false;
        const uint32 layerIndex = itLayer->second;
        return editBinding( action, bindIndex, [&layer, layerIndex]( ActionBinding& binding )
        {
            binding._layer            = layer;
            binding._cachedLayerIndex = layerIndex;
        } );
    }

    bool InputMapDef::setCurrentBinding( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding )
    {
        BindingDef* pBinding = editBindingDef( action, bindIndex );
        const auto  itLayer  = _mapLayer.find( binding._layer );
        if ( pBinding == nullptr || itLayer == _mapLayer.end() )
            return false;
        pBinding->_binding                   = binding;
        pBinding->_binding._name             = pBinding->_defaultBinding._name; // 이름은 맵 정의의 것이다 — 재배치가 바꾸면 설정이 바인딩을 잃는다
        pBinding->_binding._cachedLayerIndex = itLayer->second;                 // 받은 바인딩의 번호는 다른 정의의 것일 수 있다(사용자 바인딩)
        pBinding->_revision                  = ++_revision;
        return true;
    }

    bool InputMapDef::rebindKeyShortcut( const hashed_string& action, uint32 bindIndex, Key key, ModifierKey modifierMask )
    {
        BindingDef* pBinding    = editBindingDef( action, bindIndex );
        const bool  bValidChord = key != Key::Unknown && ( modifierMask & ~ModifierKey::All ) == ModifierKey::None;
        if ( pBinding == nullptr || bValidChord == false )
            return false;
        ActionBinding& binding        = pBinding->_binding;
        const bool     bKeyboardSlot  = binding._arrSlot[0]._deviceType == InputDeviceType::Keyboard;
        const bool     bKeyOrShortcut = binding._type == BindingType::SingleSlot || binding._type == BindingType::Shortcut;
        if ( bKeyboardSlot == false || bKeyOrShortcut == false )
        {
            SW_LOG_WARNING_ID( "InputMap.RebindBindingNotKeyboard", "rebind: binding %# of '%#' is not a keyboard key or shortcut - a key with modifiers cannot replace it", bindIndex, action.c_str() );
            return false;
        }
        // 수정 키가 없으면 단일 키, 있으면 단축키다 — 읽기(`<bind modifier>`)와 같은 규칙이라 저장 · 다시 읽기에서 종류가 바뀌지 않는다.
        binding._type         = modifierMask == ModifierKey::None ? BindingType::SingleSlot : BindingType::Shortcut;
        binding._modifierMask = modifierMask;
        binding._arrSlot[0]   = InputKey::fromKey( key );
        pBinding->_revision   = ++_revision;
        return true;
    }

    bool InputMapDef::swapKeyShortcut( const hashed_string& action, uint32 bindIndex, const hashed_string& otherAction, Key key, ModifierKey modifierMask )
    {
        const ActionBinding* pBefore = getBinding( action, bindIndex );
        if ( pBefore == nullptr )
            return false;
        const ActionBinding before         = *pBefore;
        const InputKey      keySlot        = InputKey::fromKey( key );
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

    bool InputMapDef::resetActionToDefault( const hashed_string& action )
    {
        ActionDef* pAction = editAction( action );
        if ( pAction == nullptr || pAction->_listBinding.empty() )
            return false;
        for ( BindingDef& bindingDef : pAction->_listBinding )
        {
            bindingDef._binding  = bindingDef._defaultBinding;
            bindingDef._revision = ++_revision;
        }
        return true;
    }

    void InputMapDef::resetAllBindingsToDefault()
    {
        for ( const hashed_string& actionName : _listActionName )
        {
            (void)resetActionToDefault( actionName ); // 바인딩 없는 액션은 되돌릴 것이 없다
        }
    }

    bool InputMapDef::removeBinding( const hashed_string& action, uint32 bindIndex )
    {
        ActionDef* pAction = editAction( action );
        if ( pAction == nullptr || bindIndex >= pAction->_listBinding.size() )
            return false;
        VectorUtil::removeAt( pAction->_listBinding, static_cast<size_t>( bindIndex ) );
        ++_revision;
        return true;
    }

    bool InputMapDef::removeAction( const hashed_string& action )
    {
        const auto it = _mapAction.find( action );
        if ( it == _mapAction.end() )
            return false;
        ActionDef& removed = _listAction[it->second];
        // 덮은 액션을 지우면 앞 파일의 정의가 다시 읽힌다 — 저장이 덮던 파일에 지우기로 남긴다. 앞 파일에는 원래 정의가 남아 있다(`_listShadowed`).
        if ( removed._bOverride == SW_TRUE && removed._sourceIndex < _listSource.size() )
            _listSource[removed._sourceIndex]._listRemove.push_back( action );
        (void)VectorUtil::removeSingle( _listActionName, action ); // 목록 순서가 저장 순서라 순서를 지키며 지운다
        _mapAction.erase( it );
        removed = ActionDef{}; // 칸은 번호를 지키려고 이름 없이 남긴다
        ++_revision;
        return true;
    }

    // ------------------------------------------------------------------------------
    // 레이어
    // ------------------------------------------------------------------------------
    void InputMapDef::registerLayer( const hashed_string& name, int32 priority, bool bEnabled, bool bBlockLower, bool bAlwaysOn )
    {
        ensureLayer( name, priority, bEnabled, bBlockLower, bAlwaysOn )._bImplicit = SW_FALSE;
    }

    void InputMapDef::referenceLayer( const hashed_string& name )
    {
        if ( hasLayer( name ) == false )
            ensureLayer( name )._bImplicit = SW_TRUE;
    }

    void InputMapDef::setLayerEnabled( const hashed_string& layer, bool bEnabled )
    {
        const auto it = _mapLayer.find( layer );
        if ( it != _mapLayer.end() )
            _listLayer[it->second]._bEnabled = bEnabled ? SW_TRUE : SW_FALSE;
    }

    bool InputMapDef::hasLayer( const hashed_string& layer ) const
    {
        return ContainerUtil::contains( _mapLayer, layer );
    }

    const LayerDef* InputMapDef::findLayer( const hashed_string& name ) const
    {
        const auto it = _mapLayer.find( name );
        return it != _mapLayer.end() ? &_listLayer[it->second] : nullptr;
    }

    int32 InputMapDef::getLayerPriority( const hashed_string& layer ) const
    {
        const LayerDef* pLayer = findLayer( layer );
        return pLayer != nullptr ? pLayer->_priority : 0;
    }

    void InputMapDef::collectEnabledLayers( vector<hashed_string>& outListLayer ) const
    {
        outListLayer.clear();
        for ( const LayerDef& layer : _listLayer )
        {
            if ( layer._bEnabled == SW_TRUE )
                outListLayer.push_back( layer._name );
        }
    }

    LayerDef& InputMapDef::ensureLayer( const hashed_string& name, int32 priority, bool bEnabled, bool bBlockLower, bool bAlwaysOn )
    {
        const auto it = _mapLayer.find( name );
        if ( it != _mapLayer.end() )
            return _listLayer[it->second];

        LayerDef layer{};
        layer._name        = name;
        layer._priority    = priority;
        layer._bEnabled    = bEnabled ? SW_TRUE : SW_FALSE;
        layer._bBlockLower = bBlockLower ? SW_TRUE : SW_FALSE;
        layer._bAlwaysOn   = bAlwaysOn ? SW_TRUE : SW_FALSE;
        layer._sourceIndex = _currentSourceIndex;
        _mapLayer.emplace( name, static_cast<uint32>( _listLayer.size() ) );
        _listLayer.push_back( layer );
        return _listLayer.back();
    }

    // ------------------------------------------------------------------------------
    // 액션 · 바인딩 조회
    // ------------------------------------------------------------------------------
    InputMapDef::ActionDef& InputMapDef::getOrCreateAction( const hashed_string& action, InputActionValueType valueType )
    {
        if ( ActionDef* const pFound = editAction( action ) )
        {
            if ( pFound->_valueType == InputActionValueType::Boolean )
                pFound->_valueType = valueType;
            return *pFound;
        }
        ActionDef created{};
        created._name        = action;
        created._valueType   = valueType;
        created._sourceIndex = _currentSourceIndex;
        _mapAction.emplace( action, static_cast<uint32>( _listAction.size() ) );
        _listActionName.push_back( action );
        _listAction.push_back( std::move( created ) );
        ++_revision;
        return _listAction.back();
    }

    InputMapDef::ActionDef* InputMapDef::editAction( const hashed_string& action )
    {
        const auto it = _mapAction.find( action );
        return it != _mapAction.end() ? &_listAction[it->second] : nullptr;
    }

    InputMapDef::BindingDef* InputMapDef::editBindingDef( const hashed_string& action, uint32 bindIndex )
    {
        ActionDef* pAction = editAction( action );
        return pAction != nullptr && bindIndex < pAction->_listBinding.size() ? &pAction->_listBinding[bindIndex] : nullptr;
    }

    optional<uint32> InputMapDef::findActionIndex( const hashed_string& action ) const
    {
        const auto it = _mapAction.find( action );
        return it != _mapAction.end() ? optional<uint32>{ it->second } : optional<uint32>{};
    }

    const InputMapDef::ActionDef* InputMapDef::findAction( const hashed_string& action ) const
    {
        const auto it = _mapAction.find( action );
        return it != _mapAction.end() ? &_listAction[it->second] : nullptr;
    }

    bool InputMapDef::hasAction( const hashed_string& action ) const
    {
        return ContainerUtil::contains( _mapAction, action );
    }

    bool InputMapDef::hasAllActions( std::initializer_list<const hashed_string*> listAction, string_view ownerName ) const
    {
        bool bAll = true;
        for ( const hashed_string* pAction : listAction )
        {
            bAll = hasActionChecked( *pAction, ownerName ) && bAll;
        }
        return bAll;
    }

    bool InputMapDef::hasAllActions( const vector<hashed_string>& listAction, size_t expectedCount, string_view ownerName ) const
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

    bool InputMapDef::hasActionChecked( const hashed_string& action, string_view ownerName ) const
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

    optional<uint32> InputMapDef::findActionSourceIndex( const hashed_string& action ) const
    {
        const ActionDef* pAction = findAction( action );
        if ( pAction == nullptr )
            return nullopt;
        return pAction->_sourceIndex;
    }

    bool InputMapDef::isActionOverride( const hashed_string& action ) const
    {
        const ActionDef* pAction = findAction( action );
        return pAction != nullptr && pAction->_bOverride == SW_TRUE;
    }

    bool InputMapDef::isActionRemapped( const hashed_string& action ) const
    {
        const ActionDef* pAction = findAction( action );
        if ( pAction == nullptr )
            return false;
        return ContainerUtil::containsIf( pAction->_listBinding, []( const BindingDef& bindingDef )
        { return bindingDef._binding.hasSameDefinition( bindingDef._defaultBinding ) == false; } );
    }

    uint32 InputMapDef::getBindingCount( const hashed_string& action ) const
    {
        const ActionDef* pAction = findAction( action );
        return pAction != nullptr ? static_cast<uint32>( pAction->_listBinding.size() ) : 0;
    }

    ActionTrigger InputMapDef::getBindingTrigger( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        return pBinding != nullptr ? pBinding->_trigger : ActionTrigger::Pressed;
    }

    const ActionBinding* InputMapDef::getBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionDef* pAction = findAction( action );
        if ( pAction == nullptr || bindIndex >= pAction->_listBinding.size() )
            return nullptr;
        return &pAction->_listBinding[bindIndex]._binding;
    }

    const ActionBinding* InputMapDef::getDefaultBinding( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionDef* pAction = findAction( action );
        if ( pAction == nullptr || bindIndex >= pAction->_listBinding.size() )
            return nullptr;
        return &pAction->_listBinding[bindIndex]._defaultBinding;
    }

    optional<uint32> InputMapDef::findBindingIndex( const hashed_string& action, const hashed_string& name ) const
    {
        const uint32 bindingCount = name.empty() ? 0 : getBindingCount( action );
        for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
        {
            if ( getBinding( action, bindIndex )->_name == name )
                return bindIndex;
        }
        return nullopt;
    }

    hashed_string InputMapDef::findBindingLayer( const hashed_string& action, uint32 bindIndex ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        return pBinding != nullptr ? pBinding->_layer : hashed_string{};
    }

    const ActionBinding* InputMapDef::findFirstBinding( const hashed_string& action, bool ( ActionBinding::*pAccept )() const, optional<InputDeviceType> device ) const
    {
        const ActionDef* pAction = findAction( action );
        if ( pAction == nullptr )
            return nullptr;
        for ( const BindingDef& bindingDef : pAction->_listBinding )
        {
            const bool bDeviceMatches = device.has_value() == false || bindingDef._binding.getDeviceType() == *device;
            if ( ( bindingDef._binding.*pAccept )() && bDeviceMatches )
                return &bindingDef._binding;
        }
        return nullptr;
    }

    bool InputMapDef::tryGetRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        return pBinding != nullptr && InputMapDefInternal::readRebindSlot( *pBinding, outSlot );
    }

    bool InputMapDef::tryGetDefaultRebindSlot( const hashed_string& action, const hashed_string& bindingName, InputKey& outSlot ) const
    {
        const optional<uint32> bindIndex = findBindingIndex( action, bindingName );
        const ActionBinding*   pBinding  = bindIndex.has_value() ? getDefaultBinding( action, *bindIndex ) : nullptr;
        return pBinding != nullptr && InputMapDefInternal::readRebindSlot( *pBinding, outSlot );
    }

    // ------------------------------------------------------------------------------
    // `<InputMap>` 의 레이어 · 액션 · 차이 원소 읽기
    // ------------------------------------------------------------------------------
    bool InputMapDef::readMapSettings( const XMLNode& root, ValidationContext& context, bool& outbVirtualCursorWritten )
    {
        static constexpr const utf8* kArrRootChild[] = { "layers", "layer", "action", "override", "remove" };
        PropertyWrittenSet           written;
        auto [params, bProperties] = XMLFields::readProperties<InputMapRootParams>( root, context, written );
        const bool bChildren       = root.reportUnknownChildren( kArrRootChild, context );
        if ( bProperties == false || bChildren == false )
            return false;
        outbVirtualCursorWritten = written.isWritten( params, params._virtualCursor );
        if ( params._virtualCursor == nullopt )
            return true;
        // 묶음의 첫 파일은 빈 정의에 읽으므로 앞 값이 없다. 두 파일이 적으면 이기는 값이 읽는 차례로 정해지므로 거절한다.
        if ( _virtualCursorStick != nullopt )
        {
            context.addError( "InputMap.VirtualCursorSetTwice", "sets virtualCursor but an earlier map of the bundle already did" );
            return false;
        }
        _virtualCursorStick = params._virtualCursor;
        return true;
    }

    bool InputMapDef::readLayer( const XMLNode& layerNode, ValidationContext& context, bool bAppend, const utf8* pChildName, hashed_string& outName )
    {
        auto [params, bProperties] = XMLFields::readProperties<InputMapLayerParams>( layerNode, context );
        const bool bChildren       = layerNode.reportUnknownChildren( { &pChildName, pChildName != nullptr ? size_t{ 1 } : size_t{ 0 } }, context );
        if ( bProperties == false || bChildren == false )
            return false;
        outName                   = params._name;
        const bool bLayerRepeated = bAppend && hasLayer( params._name );
        if ( bLayerRepeated && pChildName == nullptr )
        {
            context.addError( "InputMap.InputMapRedefinesLayerMap", "redefines layer '%#' that the map already has - put actions in it with <layer name=...> instead", params._name.c_str() );
            return false;
        }
        if ( hasLayer( params._name ) == false || pChildName == nullptr )
        {
            LayerDef& layer      = ensureLayer( params._name, params._priority, params._bEnabled, params._bBlockLower, params._bAlwaysOn );
            layer._virtualCursor = params._virtualCursor;
            layer._bImplicit     = SW_FALSE;
        }
        return true;
    }

    void InputMapDef::readLayerDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid )
    {
        static constexpr const utf8* kArrLayersChild[] = { "layer" };
        const XMLNode                layersNode        = root.findChild( "layers" );
        inoutbValid                                    = layersNode.reportUnknownChildren( kArrLayersChild, context ) && inoutbValid;
        for ( const XMLNode layerNode : layersNode.children( "layer" ) )
        {
            hashed_string name;
            inoutbValid = readLayer( layerNode, context, bAppend, nullptr, name ) && inoutbValid;
        }
    }

    void InputMapDef::readActionDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid )
    {
        // 더할 때는 이미 있는 액션을 다시 정의하지 못한다(두 파일이 같은 이름을 쓰면 바인딩이 섞인다). 더한 액션의 같은 레이어 충돌은 다 읽은 뒤에 본다(`countLastSourceInputConflicts`).
        const auto loadAction = [&]( const XMLNode& actionNode, const hashed_string& inheritedLayer )
        {
            // 머리 칸을 먼저 읽어 이름으로 판정한다 — 바인딩은 그 뒤에 더한다.
            InputMapActionParams params;
            if ( InputMapXML::tryReadActionParams( actionNode, context, params, inoutbValid ) == false )
                return;
            if ( bAppend && hasAction( params._name ) )
            {
                context.addError( "InputMap.InputMapDefinesActionMap", "defines action '%#' that the map already has", params._name.c_str() );
                inoutbValid = false;
                return;
            }
            InputMapXML::readActionBindings( *this, actionNode, params, inheritedLayer, context, inoutbValid );
        };

        for ( const XMLNode layerNode : root.children( "layer" ) )
        {
            hashed_string layerName;
            if ( readLayer( layerNode, context, bAppend, "action", layerName ) == false )
            {
                inoutbValid = false;
                continue;
            }
            for ( const XMLNode actionNode : layerNode.children( "action" ) )
            {
                loadAction( actionNode, layerName );
            }
        }

        // 묶음 밖의 액션은 물려받을 레이어가 없다 — 액션이나 바인딩이 `layer` 를 적는다(`InputMapXML::readAction`).
        for ( const XMLNode actionNode : root.children( "action" ) )
        {
            loadAction( actionNode, hashed_string{} );
        }

        // 차이는 앞 파일이 있어야 뜻이 있다. 묶음의 첫 파일(또는 홀로 읽는 맵)에 적은 것은 틀린 파일이다.
        const bool bHasDeltaElement = root.findChild( "override" ).isValid() || root.findChild( "remove" ).isValid();
        if ( bAppend == false && bHasDeltaElement )
        {
            context.addError( "InputMap.DiffWithoutEarlierMap", "has <override> or <remove> but no earlier map of the bundle - only a later map of a bundle can" );
            inoutbValid = false;
            return;
        }
        for ( const XMLNode node : root.children( "override" ) )
        {
            readOverride( node, context, inoutbValid );
        }
        for ( const XMLNode node : root.children( "remove" ) )
        {
            readRemove( node, context, inoutbValid );
        }
    }

    InputMapDef::ActionDef* InputMapDef::findDiffTarget( const XMLNode& node, const hashed_string& action, ValidationContext& context )
    {
        ActionDef* pAction = editAction( action );
        if ( pAction == nullptr )
        {
            context.addError( "InputMap.DiffUnknownAction", "<%#> names action '%#' that no earlier map of the bundle defines", node.getName(), action.c_str() );
            return nullptr;
        }
        if ( pAction->_bOverride == SW_TRUE )
        {
            context.addError( "InputMap.DiffTwice", "<%#> names action '%#' that %# already overrode - one diff per action, or the winner depends on the load order", node.getName(),
                              action.c_str(), _listSource[pAction->_sourceIndex]._assetPath.c_str() );
            return nullptr;
        }
        if ( pAction->_sourceIndex == _currentSourceIndex )
        {
            context.addError( "InputMap.DiffSameFile", "<%#> names action '%#' that the same file defines - edit the definition instead", node.getName(), action.c_str() );
            return nullptr;
        }
        return pAction;
    }

    void InputMapDef::shadowActionDefinition( const ActionDef& action )
    {
        SourceActionSnapshot snapshot;
        snapshot._action      = action._name;
        snapshot._valueType   = action._valueType;
        snapshot._listBinding = action.makeCurrentBindings();
        _listSource[action._sourceIndex]._listShadowed.push_back( std::move( snapshot ) );
    }

    void InputMapDef::readOverride( const XMLNode& node, ValidationContext& context, bool& inoutbValid )
    {
        // 머리 칸을 먼저 읽어 덮을 대상을 이름으로 찾는다 — 바인딩은 그 뒤에 더한다.
        InputMapActionParams params;
        if ( InputMapXML::tryReadActionParams( node, context, params, inoutbValid ) == false )
            return;
        ActionDef* const pAction = findDiffTarget( node, params._name, context );
        if ( pAction == nullptr )
        {
            inoutbValid = false;
            return;
        }
        shadowActionDefinition( *pAction );
        // `layer` 를 적지 않은 덮기는 덮는 액션의 레이어에 남는다 — 차이는 키만 적으면 된다.
        const hashed_string inheritedLayer = pAction->_listBinding.empty() ? hashed_string{} : pAction->_listBinding.front()._binding._layer;
        pAction->_listBinding.clear();
        pAction->_sourceIndex = _currentSourceIndex;
        pAction->_bOverride   = SW_TRUE;
        ++_revision; // 바인딩을 비웠다
        InputMapXML::readActionBindings( *this, node, params, inheritedLayer, context, inoutbValid );
    }

    void InputMapDef::readRemove( const XMLNode& node, ValidationContext& context, bool& inoutbValid )
    {
        auto [params, bProperties] = XMLFields::readProperties<InputMapRemoveParams>( node, context );
        const bool bChildren       = node.reportUnknownChildren( {}, context );
        if ( bProperties == false || bChildren == false )
        {
            inoutbValid = false;
            return;
        }
        ActionDef* const pAction = findDiffTarget( node, params._name, context );
        if ( pAction == nullptr )
        {
            inoutbValid = false;
            return;
        }
        shadowActionDefinition( *pAction );
        (void)removeAction( params._name ); // 바로 위에서 찾았다
        _listSource[_currentSourceIndex]._listRemove.push_back( params._name );
    }

    // ------------------------------------------------------------------------------
    // 파일 쓰기
    // ------------------------------------------------------------------------------
    bool InputMapDef::saveToAsset( const AbsolutePath& absPath ) const
    {
        if ( absPath.str().empty() )
            return false;
        XMLDocument doc;
        return fillMapDocument( doc ) && InputMapDefInternal::saveDocument( doc, absPath );
    }

    bool InputMapDef::saveToString( string& outText ) const
    {
        XMLDocument doc;
        if ( fillMapDocument( doc ) == false )
            return false;
        outText = doc.saveToString();
        return true;
    }

    bool InputMapDef::writeSourceText( uint32 sourceIndex, string& outText ) const
    {
        XMLDocument doc;
        if ( fillSourceDocument( sourceIndex, doc ) == false )
            return false;
        outText = doc.saveToString();
        return true;
    }

    bool InputMapDef::saveSourceToAsset( uint32 sourceIndex, const AbsolutePath& absPath ) const
    {
        XMLDocument doc;
        return fillSourceDocument( sourceIndex, doc ) && InputMapDefInternal::saveDocument( doc, absPath );
    }

    bool InputMapDef::fillMapDocument( XMLDocument& outDoc ) const
    {
        const XMLNode      root = outDoc.appendRoot( "InputMap" );
        InputMapRootParams rootParams;
        rootParams._virtualCursor = _virtualCursorStick;
        XMLFields::writeProperties( root, rootParams );

        const XMLNode layersNode = root.appendChild( "layers" );
        for ( const LayerDef& layer : _listLayer )
        {
            InputMapDefInternal::writeLayer( layersNode, layer );
        }

        // 액션은 등록 순서대로 쓴다. 그래야 다시 읽은 맵의 액션 순서가 같다.
        bool bAllWritten = true;
        for ( const hashed_string& actionName : _listActionName )
        {
            bAllWritten = InputMapXML::writeAction( root, *this, actionName ) && bAllWritten;
        }
        return bAllWritten;
    }

    bool InputMapDef::fillSourceDocument( uint32 sourceIndex, XMLDocument& outDoc ) const
    {
        const SourceRecord& source = _listSource[sourceIndex];
        const XMLNode       root   = outDoc.appendRoot( "InputMap" );
        if ( source._bVirtualCursor == SW_TRUE )
        {
            InputMapRootParams rootParams;
            rootParams._virtualCursor = _virtualCursorStick;
            XMLFields::writeProperties( root, rootParams );
        }

        const bool bOwnsLayer = ContainerUtil::containsIf( _listLayer, [sourceIndex]( const LayerDef& layer )
        { return layer._sourceIndex == sourceIndex && layer._bImplicit == SW_FALSE; } );
        if ( bOwnsLayer )
        {
            const XMLNode layersNode = root.appendChild( "layers" );
            for ( const LayerDef& layer : _listLayer )
            {
                if ( layer._sourceIndex == sourceIndex && layer._bImplicit == SW_FALSE )
                    InputMapDefInternal::writeLayer( layersNode, layer );
            }
        }

        // 원래 차례대로 — 자기 정의(지금 맵에 있는 것, 뒤 파일이 덮거나 지운 것), 덮기, 지우기.
        bool       bAllWritten        = true;
        const auto writeOwnedElements = [&]( const utf8* pElementName, uint8 bOverride )
        {
            for ( const ActionDef& action : _listAction )
            {
                const bool bOwned = action._name.empty() == false && action._sourceIndex == sourceIndex;
                if ( bOwned && action._bOverride == bOverride )
                    bAllWritten = InputMapXML::writeActionElement( root, pElementName, action._name, action._valueType, action.makeCurrentBindings() ) && bAllWritten;
            }
        };
        writeOwnedElements( "action", SW_FALSE );
        for ( const SourceActionSnapshot& snapshot : source._listShadowed )
        {
            bAllWritten = InputMapXML::writeActionElement( root, "action", snapshot._action, snapshot._valueType, snapshot._listBinding ) && bAllWritten;
        }
        writeOwnedElements( "override", SW_TRUE );
        for ( const hashed_string& actionName : source._listRemove )
        {
            InputMapRemoveParams removeProperties;
            removeProperties._name = actionName;
            XMLFields::writeProperties( root.appendChild( "remove" ), removeProperties );
        }
        return bAllWritten;
    }

    // ------------------------------------------------------------------------------
    // 겹침 검사
    // ------------------------------------------------------------------------------
    bool InputMapDef::tryGetSameLayerInputConflict( const hashed_string& action, uint32 bindIndex, hashed_string& outOtherAction ) const
    {
        const ActionBinding* pBinding = getBinding( action, bindIndex );
        if ( pBinding == nullptr )
            return false;
        const uint32 slotCount  = BindingTypes::getConflictSlotCount( pBinding->_type );
        const bool   bEmptySlot = pBinding->_type == BindingType::SingleSlot && pBinding->_arrSlot[0] == InputKey::fromKey( Key::Unknown ); // 재배치로 채울 빈 키 자리 — 아무 입력도 받지 않는다
        if ( slotCount == 0 || bEmptySlot )
            return false;
        for ( const ActionDef& otherAction : _listAction )
        {
            if ( otherAction._name == action )
                continue;
            for ( const BindingDef& otherDef : otherAction._listBinding )
            {
                const ActionBinding& other      = otherDef._binding;
                bool                 bSameInput = other._type == pBinding->_type && other._layer == pBinding->_layer && other._trigger == pBinding->_trigger &&
                                                  other._modifierMask == pBinding->_modifierMask;
                for ( uint32 slotIndex = 0; bSameInput && slotIndex < slotCount; ++slotIndex )
                {
                    bSameInput = other._arrSlot[slotIndex] == pBinding->_arrSlot[slotIndex];
                }
                if ( bSameInput )
                {
                    outOtherAction = otherAction._name;
                    return true;
                }
            }
        }
        return false;
    }

    uint32 InputMapDef::countLastSourceInputConflicts( string_view sourceName ) const
    {
        uint32 conflictCount = 0;
        for ( const ActionDef& action : _listAction )
        {
            const uint32 bindCount = action._sourceIndex == _currentSourceIndex ? static_cast<uint32>( action._listBinding.size() ) : 0;
            for ( uint32 bindIndex = 0; bindIndex < bindCount; ++bindIndex )
            {
                hashed_string other{};
                if ( tryGetSameLayerInputConflict( action._name, bindIndex, other ) == false )
                    continue;
                InputMapDefInternal::logSameLayerConflict( sourceName, action._name, other, action._listBinding[bindIndex]._binding._layer );
                ++conflictCount;
            }
        }
        return conflictCount;
    }

    uint32 InputMapDef::countAllSameLayerInputConflicts( string_view sourceName ) const
    {
        uint32                conflictCount = 0;
        vector<hashed_string> listVisited;
        for ( const ActionDef& action : _listAction )
        {
            for ( uint32 bindIndex = 0; bindIndex < static_cast<uint32>( action._listBinding.size() ); ++bindIndex )
            {
                hashed_string other{};
                if ( tryGetSameLayerInputConflict( action._name, bindIndex, other ) == false || VectorUtil::contains( listVisited, other ) )
                    continue; // 짝의 앞쪽에서 이미 알렸다
                InputMapDefInternal::logSameLayerConflict( sourceName, action._name, other, action._listBinding[bindIndex]._binding._layer );
                ++conflictCount;
            }
            listVisited.push_back( action._name );
        }
        return conflictCount;
    }

    uint32 InputMapDef::countUnknownHoldActions( string_view sourceName ) const
    {
        uint32 count = 0;
        for ( const ActionDef& action : _listAction )
        {
            for ( const BindingDef& bindingDef : action._listBinding )
            {
                const hashed_string& holdAction = bindingDef._binding._holdAction;
                if ( holdAction.empty() || hasAction( holdAction ) )
                    continue;
                SW_LOG_ERROR_ID( "InputMap.HoldActionUnknown", "InputMap %#: 액션 '%#' 의 hold 액션 '%#' 이 없습니다", sourceName, action._name.c_str(), holdAction.c_str() );
                ++count;
            }
        }
        return count;
    }

    uint32 InputMapDef::countVirtualCursorConflicts( string_view sourceName, const InputMapLayerStack& layerStack ) const
    {
        uint32 conflictCount = 0;
        for ( const ActionDef& action : _listAction )
        {
            for ( const BindingDef& bindingDef : action._listBinding )
            {
                if ( reportVirtualCursorConflict( sourceName, action._name, bindingDef._binding, layerStack ) )
                    ++conflictCount;
            }
        }
        return conflictCount;
    }

    bool InputMapDef::reportVirtualCursorConflict( string_view sourceName, const hashed_string& action, const ActionBinding& binding, const InputMapLayerStack& layerStack ) const
    {
        return InputMapDefInternal::reportCursorBinding( findConflictingVirtualCursor( binding._layer, layerStack ), sourceName, action, binding );
    }

    bool InputMapDef::canStackLayers( const vector<hashed_string>& listLayer, string_view sourceName ) const
    {
        optional<GamepadStick> cursor = nullopt;
        for ( const hashed_string& layer : listLayer )
        {
            const LayerDef* pLayer = findLayer( layer );
            if ( pLayer != nullptr && pLayer->_virtualCursor != nullopt )
                cursor = pLayer->_virtualCursor;
        }
        if ( cursor == nullopt )
            return true; // 겹칠 커서가 없다 — 허브는 시작할 때 미니게임마다 묻는데 바인딩을 모두 훑을 까닭이 없다
        uint32 conflictCount = 0;
        for ( const ActionDef& action : _listAction )
        {
            for ( const BindingDef& bindingDef : action._listBinding )
            {
                const ActionBinding& binding = bindingDef._binding;
                const LayerDef*      pLayer  = findLayer( binding._layer );
                const bool           bFires  = VectorUtil::contains( listLayer, binding._layer ) || ( pLayer != nullptr && pLayer->_bAlwaysOn == SW_TRUE );
                if ( bFires && InputMapDefInternal::reportCursorBinding( cursor, sourceName, action._name, binding ) )
                    ++conflictCount;
            }
        }
        return conflictCount == 0;
    }

    optional<GamepadStick> InputMapDef::findActiveVirtualCursor( const InputMapLayerStack& layerStack ) const
    {
        if ( _virtualCursorStick != nullopt )
            return _virtualCursorStick;
        for ( const LayerDef& layer : _listLayer )
        {
            if ( layer._virtualCursor != nullopt && layerStack.isLayerActive( layer, *this ) )
                return layer._virtualCursor;
        }
        return nullopt;
    }

    optional<GamepadStick> InputMapDef::findConflictingVirtualCursor( const hashed_string& layer, const InputMapLayerStack& layerStack ) const
    {
        if ( _virtualCursorStick != nullopt )
            return _virtualCursorStick;
        for ( const LayerDef& cursorLayer : _listLayer )
        {
            if ( cursorLayer._virtualCursor != nullopt && layerStack.canLayersFireTogether( cursorLayer._name, layer, *this ) )
                return cursorLayer._virtualCursor;
        }
        return nullopt;
    }
} // namespace sw

#include "InputMapDef.cpp.gen.inl"
