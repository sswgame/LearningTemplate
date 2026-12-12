#include "pch.h"

#include "Engine/Input/DebugKeyActionsSubsystem.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Input/IInputDevice.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Input/Map/InputRemapSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kRootElement = "DebugKeyBindings";
        constexpr const utf8* kBindElement = "bind";
        /**
         * @brief 키보드 키 · 단축키 바인딩의 수정 키(`Ctrl+Shift`, 없으면 `None`)입니다. 이 속성이 있으면 수정 키까지 바꾼 재배치다(`InputMap::rebindKeyShortcut`).
         * @details 없는 줄은 방아쇠 키만 바꾼다(`rebindSlot`) — 수정 키를 적기 전에 저장한 파일의 뜻 그대로다.
         */
        constexpr const utf8* kModifierAttribute = "modifier";
        constexpr const utf8* kNoModifier        = "None";
        /** @brief `DebugKeyAction` 순서의 액션 이름입니다. */
        constexpr const utf8* kArrActionText[] = { InputMapDefaults::kReloadShadersAction, InputMapDefaults::kReloadGameAction, InputMapDefaults::kReloadEditorAction };
        static_assert( sizeof( kArrActionText ) / sizeof( kArrActionText[0] ) == kEnumCount<DebugKeyAction>, "one name per DebugKeyAction" );
    } // namespace

    DebugKeyActionsSubsystem::DebugKeyActionsSubsystem()
        : _mapDebugAction{ nullptr }
        , _userBindingsPath{}
        , _arrActionName{}
        , _titleLayerName{}
        , _bBound{ SW_FALSE }
    {
    }

    DebugKeyActionsSubsystem::~DebugKeyActionsSubsystem() = default;

    void DebugKeyActionsSubsystem::update( InputSubsystem& inputManager, RealSeconds deltaTime )
    {
        if ( _bBound == false )
        {
            _mapDebugAction = createInputMap( AssetID{ engine::getSubsystem<EngineDefaultAssets>()._debugKeyInputMap.get() } );
            _bBound         = SW_TRUE;
            // 이름은 여기서 한 번 intern 한다 — 프레임마다 묻는 이름을 글로 넘기면 묻을 때마다 이름 풀의 샤드 잠금을 지난다. 생성자는 풀보다 먼저 설 수 있어 쓰지 않는다.
            for ( size_t actionIndex = 0; actionIndex < kEnumCount<DebugKeyAction>; ++actionIndex )
            {
                _arrActionName[actionIndex] = hashed_string( kArrActionText[actionIndex] );
            }
            _titleLayerName = hashed_string( InputMapDefaults::kTitleLayerName );
            // 플레이어가 디버그 키(콘솔 여는 키 …)를 바꿨으면 에셋의 기본 위에 입힌다. 읽지 못한 파일은 로그가 알리고 기본 키로 돈다.
            if ( _userBindingsPath.empty() == false )
                (void)loadUserBindings( *_mapDebugAction, _userBindingsPath ); // 실패는 loadUserBindings 가 경고로 남긴다
        }

        // _mapDebugAction 은 위에서 처음 한 번 만든 뒤로 계속 있으므로 nullptr 일 수 없다.

        if ( _mapDebugAction->hasLayer( _titleLayerName ) )
            _mapDebugAction->setLayerEnabled( _titleLayerName, false );
        _mapDebugAction->setInputManager( &inputManager );
        _mapDebugAction->update( deltaTime.count() );
    }

    void DebugKeyActionsSubsystem::reset()
    {
        _mapDebugAction.reset();
        _bBound = SW_FALSE;
    }

    unique_ptr<InputMap> DebugKeyActionsSubsystem::createInputMap( const AssetID& assetID )
    {
        const string_view     inputMapPath = assetID.view();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        unique_ptr<InputMap>  map = make_unique<InputMap>();
        // 셸 단축키와 개발 콘솔은 콘솔이 키보드를 쥔 동안에도 키를 받아야 한다(닫는 키 · 편집 키).
        map->setKeyboardFocusIgnored( true );
        // 리로드 단축키(Ctrl+F6~F8)는 에디터 패널이 키보드를 쥔 편집 모드에서도 받는다. 맨 키(`~`)는 여전히 가린다.
        map->setToolShortcutReader( true );
        if ( inputMapPath.empty() || map->loadFromAsset( assetID ) == false )
        {
            map->clear();
            SW_LOG_ERROR_ID( "DebugKeyActionsSubsystem.DebugKeyMapCould", "Debug key map '%#' could not be loaded - debug key actions stay unbound", inputMapPath );
        }
        return map;
    }

    bool DebugKeyActionsSubsystem::wasActionTriggered( DebugKeyAction action ) const
    {
        if ( _mapDebugAction == nullptr )
            return false;
        return _mapDebugAction->wasActionTriggered( _arrActionName[static_cast<size_t>( action )] );
    }

    AbsolutePath DebugKeyActionsSubsystem::makeUserBindingsPath( const AbsolutePath& userSettingsFilePath )
    {
        if ( userSettingsFilePath.empty() )
            return {};
        return userSettingsFilePath.getParent().join( kUserBindingsFileName );
    }

    bool DebugKeyActionsSubsystem::saveUserBindings( const InputMap& map, const AbsolutePath& filePath )
    {
        if ( filePath.empty() )
            return false;

        XMLDocument doc;
        XMLNode     root         = doc.appendRoot( kRootElement );
        uint32      changedCount = 0;
        for ( const hashed_string& action : map.getActionNames() )
        {
            const uint32 bindingCount = map.getBindingCount( action );
            for ( uint32 bindIndex = 0; bindIndex < bindingCount; ++bindIndex )
            {
                InputSlot current{};
                InputSlot defaultSlot{};
                // 키 하나로 바꿀 수 없는 바인딩(합성 축, 스틱)은 재배치 대상이 아니다.
                if ( map.findRebindSlot( action, bindIndex, current ) == false || map.findDefaultRebindSlot( action, bindIndex, defaultSlot ) == false )
                    continue;
                // 키보드 키 · 단축키는 수정 키도 재배치의 일부다 — Ctrl+D 를 Ctrl+Shift+D 로 바꾸면 방아쇠 키가 같아도 바뀐 것이다.
                const ActionBinding* pCurrent       = map.getBinding( action, bindIndex );
                const ActionBinding* pDefault       = map.getDefaultBinding( action, bindIndex );
                const bool           bKeyboardChord = pCurrent != nullptr && pDefault != nullptr && pCurrent->_arrSlot[0]._deviceKind == InputDeviceKind::Keyboard &&
                                            ( pCurrent->_kind == BindingKind::SingleSlot || pCurrent->_kind == BindingKind::Shortcut );
                const bool bModifierChanged = bKeyboardChord && pCurrent->_modifierMask != pDefault->_modifierMask;
                if ( current == defaultSlot && bModifierChanged == false )
                    continue;
                const string slotText = InputSlot::toText( current );
                if ( slotText.empty() )
                    continue; // 키보드, 마우스, 패드가 아닌 슬롯은 문자열로 적을 수 없다
                DebugKeyRebindParams params;
                params._action         = action;
                params._index          = static_cast<int32>( bindIndex );
                params._slot           = slotText;
                const XMLNode bindNode = root.appendChild( kBindElement );
                XMLFields::writeProperties( bindNode, params );
                if ( bKeyboardChord )
                {
                    const string modifierText = InputRemapSerializer::formatModifierNames( pCurrent->_modifierMask );
                    bindNode.appendAttribute( kModifierAttribute, modifierText.empty() ? kNoModifier : modifierText.c_str() );
                }
                ++changedCount;
            }
        }

        // 바꾼 것이 없으면 파일을 두지 않는다 — 기본 키로 되돌린 플레이어에게 낡은 파일이 남지 않게 한다.
        if ( changedCount == 0 )
            return FileUtil::exists( filePath ) == false || FileUtil::removeFile( filePath ).has_value();
        return doc.saveCompleteToFile( filePath );
    }

    bool DebugKeyActionsSubsystem::loadUserBindings( InputMap& map, const AbsolutePath& filePath )
    {
        if ( filePath.empty() || FileUtil::exists( filePath ) == false )
            return true;

        // 플레이어 파일(`saveUserBindings` 가 디스크에 쓴 것)이라 디스크 입구로 읽는다.
        XMLDocument doc;
        if ( doc.loadFromFile( filePath ) == false )
        {
            SW_LOG_WARNING_ID( "DebugKeyActionsSubsystem.DebugKeyUserBindings", "Debug key user bindings '%#' could not be read - the default keys are used", filePath.str() );
            return false;
        }
        const XMLNode root = doc.getRoot( kRootElement );
        if ( root.isValid() == false )
        {
            SW_LOG_WARNING_ID( "DebugKeyActionsSubsystem.DebugKeyUserBindings2", "Debug key user bindings '%#' has no <%#> root - the default keys are used", filePath.str(), kRootElement );
            return false;
        }
        for ( XMLNode bindNode = root.findChild( kBindElement ); bindNode.isValid(); bindNode = bindNode.findNextSibling( kBindElement ) )
        {
            // `modifier` 는 적지 않음(슬롯만 바꿈) · `None`(수정 키 없음) · 이름 셋이라 스키마 칸이 아니다.
            InputSlot slot{};
            auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<DebugKeyRebindParams>( bindNode, filePath.str(), { kModifierAttribute } );
            if ( bParamsRead == false || InputSlot::tryParse( params._slot, slot ) == false )
            {
                SW_LOG_WARNING_ID( "DebugKeyActionsSubsystem.DebugKeyUserBindings3", "Debug key user bindings '%#': a <bind> with action '%#' and slot '%#' cannot be read - skipped", filePath.str(), params._action.c_str(),
                                   params._slot.c_str() );
                continue;
            }
            const hashed_string& action        = params._action;
            const int32          bindIndex     = params._index;
            const utf8*          pModifierText = bindNode.findAttribute( kModifierAttribute );
            bool                 bApplied      = false;
            if ( map.hasAction( action ) && pModifierText == nullptr )
            {
                bApplied = map.rebindSlot( action, slot, static_cast<uint32>( bindIndex ) );
            }
            else if ( map.hasAction( action ) )
            {
                uint8      modifierMask = ModifierKey::None;
                const bool bNoModifier  = StringUtil::equals( pModifierText, kNoModifier, TextCase::IgnoreCase );
                const bool bKnown       = bNoModifier || InputRemapSerializer::tryParseModifierNames( pModifierText, modifierMask );
                bApplied                = bKnown && slot._deviceKind == InputDeviceKind::Keyboard &&
                           map.rebindKeyShortcut( action, static_cast<uint32>( bindIndex ), static_cast<Key>( slot._controlIndex ), modifierMask );
            }
            if ( bApplied == false )
                SW_LOG_WARNING_ID( "DebugKeyActionsSubsystem.DebugKeyUserBindings4", "Debug key user bindings '%#': action '%#' cannot take '%#' as binding %# - skipped", filePath.str(), action.c_str(), params._slot.c_str(), bindIndex );
        }
        return true;
    }

    bool DebugKeyActionsSubsystem::saveUserBindings() const
    {
        if ( _mapDebugAction == nullptr )
            return false;
        return saveUserBindings( *_mapDebugAction, _userBindingsPath );
    }
} // namespace sw

namespace sw
{
    // 셸 디버그 키 맵 — 호스트 루프가 프레임마다 돌리고 개발 도구 · 개발 명령이 읽는다. 맵은 처음 돌 때 만든다(기동 단계의 입력 매니저에 붙는다).
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( DebugKeyActionsSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( DebugKeyActionsSubsystem ) );
} // namespace sw
