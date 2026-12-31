#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsEngineHandlers.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/WindowMonitor.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct UserSettingsEngineHandlersInternal
        {
            static constexpr utf8 kHold[]       = "hold";
            static constexpr utf8 kToggle[]     = "toggle";
            static constexpr utf8 kWindowed[]   = "windowed";
            static constexpr utf8 kBorderless[] = "borderless";
            /** @brief 해상도 한 변의 하한입니다. 0 이나 터무니없는 값은 데이터 오타로 봅니다. 상한은 스왑체인 텍스처 한 변 상한(`constant::texture::kMaxDimension2D`)이다. */
            static constexpr uint32 kMinResolution = 320;

            /** @brief 값을 에셋 태그 축 `param` 의 값으로 넣습니다(`AssetTags::setAxisValue`). 그 축에 기댄 에셋은 다음 프레임에 다시 읽힌다. */
            static bool applyAssetTag( const UserSettingApplyParams& context )
            {
                // 모르는 축 · 여러 값 축 · 닫힌 목록 밖의 값은 `AssetTags` 가 오류로 남긴다 — 스키마의 param 오타가 조용히 지나가지 않는다.
                return engine::EngineScopeUtil::getSubsystem<AssetTags>().setAxisValue( context._param, context._value );
            }

            static bool parseValue( string_view text, float32& outValue ) { return StringUtil::parseFloat( text, outValue ); }
            static bool parseValue( string_view text, bool& outbValue ) { return StringUtil::tryParseBool( text, outbValue ); }
            static bool parseValue( string_view text, GyroAimMode& outValue )
            {
                const auto mode = EnumNameCache::tryParseEnum<GyroAimMode>( text );
                outValue        = mode.value_or( GyroAimMode::Off );
                return mode.has_value();
            }

            /**
             * @brief 입력 접근성 칸 하나를 고치는 핸들러의 몸통입니다 — 글을 @p TValue 로 읽고, 입력 맵이 있으면 @p apply 로 칸에 넣습니다.
             * @details 입력 맵이 아직 없어도(게임이 맵을 만들기 전) 읽기만 통과하면 받은 것으로 친다. 맵이 생긴 뒤의 다시 적용이 넣는다.
             */
            template <typename TValue, typename TApply>
            static bool applyAccessibility( InputMap* pInputMap, string_view text, TApply&& apply )
            {
                TValue value{};
                if ( parseValue( text, value ) == false )
                    return false;
                if ( pInputMap != nullptr )
                    apply( pInputMap->getMutableAccessibilitySettings(), value );
                return true;
            }

            /** @brief `1920x1080` 형식의 글을 만듭니다. */
            static string formatResolution( int32 width, int32 height )
            {
                utf8 arrText[constant::buffer::kMax32]{};
                formatstring( arrText, constant::buffer::kMax32, "%#x%#", width, height );
                return string( arrText );
            }

            static bool isToggleModeName( string_view value )
            {
                return StringUtil::equals( value, UserSettingsEngineHandlersInternal::kHold ) ||
                       StringUtil::equals( value, UserSettingsEngineHandlersInternal::kToggle );
            }

            /** @brief `1920x1080` 을 읽습니다. */
            static bool tryParseResolution( string_view text, uint32& outWidth, uint32& outHeight )
            {
                using Internal         = UserSettingsEngineHandlersInternal;
                const size_t xPosition = text.find_first_of( "xX" );
                if ( xPosition == string_view::npos )
                    return false;
                int32 width{ 0 };
                int32 height{ 0 };
                if ( StringUtil::parseInt( text.substr( 0, xPosition ), width ) == false || StringUtil::parseInt( text.substr( xPosition + 1 ), height ) == false )
                    return false;
                const bool bWidthInRange  = static_cast<int32>( Internal::kMinResolution ) <= width && width <= static_cast<int32>( constant::texture::kMaxDimension2D );
                const bool bHeightInRange = static_cast<int32>( Internal::kMinResolution ) <= height && height <= static_cast<int32>( constant::texture::kMaxDimension2D );
                if ( bWidthInRange == false || bHeightInRange == false )
                    return false;
                outWidth  = static_cast<uint32>( width );
                outHeight = static_cast<uint32>( height );
                return true;
            }

            /** @brief `windowed` 와 `borderless` 를 읽습니다. */
            static bool tryParseWindowMode( string_view text, WindowDisplayMode& outMode )
            {
                if ( StringUtil::equals( text, UserSettingsEngineHandlersInternal::kWindowed ) )
                {
                    outMode = WindowDisplayMode::Windowed;
                    return true;
                }
                if ( StringUtil::equals( text, UserSettingsEngineHandlersInternal::kBorderless ) )
                {
                    outMode = WindowDisplayMode::BorderlessFullscreen;
                    return true;
                }
                return false;
            }
        };
    } // namespace

    UserSettingsEngineHandlers::UserSettingsEngineHandlers()
        : _targets{}
        , _listBindingInputMap{}
        , _displayRequest{}
        , _listDisplayResolution{}
        , _resolutionGeneration{ 0 }
        , _bDisplayDirty{ SW_FALSE }
        , _bResolutionProbed{ SW_FALSE }
        , _listRegistration{}
    {
    }

    void UserSettingsEngineHandlers::initialize( const UserSettingsTargets& targets, UserSettingsHandlerRegistry& registry )
    {
        _targets = targets;
        _listRegistration.push_back( registry.registerHandler( "input.mouseSensitivity", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyMouseSensitivity, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.gamepadSensitivity", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyGamepadSensitivity, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.invertX", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyInvertX, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.invertY", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyInvertY, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.stickDeadzone", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyStickDeadzone, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.gyroAim", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyGyroAim, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.gyroSensitivity", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyGyroSensitivity, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "input.toggleMode", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyToggleMode, this ),
                                                               SW_DELEGATE_FUNCTION( UserSettingValueFilterDelegate, &UserSettingsEngineHandlersInternal::isToggleModeName ) ) );
        _listRegistration.push_back( registry.registerHandler( UserSettingsSchema::kKeyBindingHandler, SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyKeyBinding, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "localization.language", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyLanguage, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "display.windowMode", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyWindowMode, this ),
                                                               SW_DELEGATE_FUNCTION( UserSettingValueFilterDelegate, &UserSettingsEngineHandlers::isWindowModeName ) ) );
        _listRegistration.push_back( registry.registerHandler( "display.resolution", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyResolution, this ),
                                                               SW_DELEGATE_FUNCTION( UserSettingValueFilterDelegate, &UserSettingsEngineHandlers::isResolutionText ) ) );
        _listRegistration.push_back( registry.registerHandler( "display.vsync", SW_DELEGATE_METHOD( UserSettingHandlerDelegate, &UserSettingsEngineHandlers::applyVSync, this ) ) );
        _listRegistration.push_back( registry.registerHandler( "asset.tag", SW_DELEGATE_FUNCTION( UserSettingHandlerDelegate, &UserSettingsEngineHandlersInternal::applyAssetTag ) ) );
        _listRegistration.push_back( registry.registerOptionProvider( "display.resolutions",
                                                                      SW_DELEGATE_METHOD( UserSettingOptionProviderDelegate, &UserSettingsEngineHandlers::collectResolutions, this ) ) );
        _listRegistration.push_back( registry.registerOptionProvider( "localization.languages",
                                                                      SW_DELEGATE_METHOD( UserSettingOptionProviderDelegate, &UserSettingsEngineHandlers::collectLanguages, this ) ) );
        // 기능 폴더가 스스로 올린 묶음(오디오의 `audio.*`)도 스키마를 읽기 전에 올린다 — 그 폴더를 짓지 않는 구성에는 없다.
        UserSettingsHandlerSetAutoRegister::registerAll( registry, _listRegistration );
    }

    void UserSettingsEngineHandlers::shutdown()
    {
        _listRegistration.clear(); // 핸들러가 가리키는 이 객체의 상태를 비우기 전에 뗀다
        _targets = UserSettingsTargets{};
        _listBindingInputMap.clear();
        _bDisplayDirty = SW_FALSE;
    }

    bool UserSettingsEngineHandlers::addBindingInputMap( InputMap& inputMap )
    {
        for ( const InputMap* pInputMap : _listBindingInputMap )
        {
            if ( pInputMap == &inputMap )
                return false;
        }
        _listBindingInputMap.push_back( &inputMap );
        return true;
    }

    void UserSettingsEngineHandlers::removeBindingInputMap( const InputMap& inputMap )
    {
        VectorUtil::removeSingle( _listBindingInputMap, &inputMap );
    }

    InputMap* UserSettingsEngineHandlers::findBindingInputMap( const hashed_string& action ) const
    {
        if ( _targets._pInputMap != nullptr && _targets._pInputMap->getDef().hasAction( action ) )
            return _targets._pInputMap;
        for ( InputMap* pInputMap : _listBindingInputMap )
        {
            if ( pInputMap->getDef().hasAction( action ) )
                return pInputMap;
        }
        return nullptr;
    }

    bool UserSettingsEngineHandlers::consumeDisplayRequest( DisplaySettingsRequest& outRequest )
    {
        if ( _bDisplayDirty == false )
            return false;
        _bDisplayDirty = SW_FALSE;
        outRequest     = _displayRequest;
        return true;
    }

    bool UserSettingsEngineHandlers::applyMouseSensitivity( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<float32>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, float32 sensitivity )
        { settings._mouseSensitivity = float2{ sensitivity, sensitivity }; } );
    }

    bool UserSettingsEngineHandlers::applyGamepadSensitivity( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<float32>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, float32 sensitivity )
        { settings._gamepadSensitivity = float2{ sensitivity, sensitivity }; } );
    }

    bool UserSettingsEngineHandlers::applyGyroAim( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<GyroAimMode>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, GyroAimMode mode )
        { settings._gyroMode = mode; } );
    }

    bool UserSettingsEngineHandlers::applyGyroSensitivity( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<float32>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, float32 sensitivity )
        { settings._gyroSensitivity = sensitivity; } );
    }

    bool UserSettingsEngineHandlers::applyInvertX( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<bool>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, bool bInvert )
        { settings._bInvertX = bInvert; } );
    }

    bool UserSettingsEngineHandlers::applyInvertY( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<bool>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, bool bInvert )
        { settings._bInvertY = bInvert; } );
    }

    bool UserSettingsEngineHandlers::applyStickDeadzone( const UserSettingApplyParams& context ) const
    {
        return UserSettingsEngineHandlersInternal::applyAccessibility<float32>( _targets._pInputMap, context._value, []( InputMap::AccessibilitySettings& settings, float32 deadzone )
        { settings._stickDeadzoneOverride = deadzone; } );
    }

    bool UserSettingsEngineHandlers::applyToggleMode( const UserSettingApplyParams& context ) const
    {
        // 토글 목록은 맵 정의와 따로 남으므로(`InputMap::AccessibilitySettings`) 액션이 아직 없어도 적어 둔다 — 게임이 맵을 만들면 그대로 평가된다.
        if ( _targets._pInputMap == nullptr )
            return true;
        _targets._pInputMap->getMutableAccessibilitySettings().setToggleAction( hashed_string( context._param ),
                                                                                StringUtil::equals( context._value, UserSettingsEngineHandlersInternal::kToggle ) );
        return true;
    }

    bool UserSettingsEngineHandlers::applyKeyBinding( const UserSettingApplyParams& context ) const
    {
        if ( context._pDef == nullptr )
            return true;
        const UserSettingDef& def = *context._pDef;
        // 액션은 게임 · UI 가 입력 맵을 만든 뒤에야 있다. 없으면 건너뛰고, 맵이 생긴 뒤의 다시 적용(`reapplyAll` · `addKeyBindingInputMap`)에서 적용된다.
        InputMap* pInputMap = findBindingInputMap( def._action );
        if ( pInputMap == nullptr )
            return true;

        const optional<uint32> bindIndex = pInputMap->getDef().findBindingIndex( def._action, def._binding );
        if ( bindIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UserSettings.KeyBindingUnknownBinding", "키 바인딩 '%#': 입력 맵의 액션 '%#' 에 이름이 '%#' 인 바인딩이 없다", def._id.c_str(), def._action.c_str(), def._binding.c_str() );
            return false;
        }

        // 빈 값은 "입력 맵의 기본 바인딩" 이다. 기본으로 되돌린 설정이 지난번 리바인딩을 그대로 남기면 안 된다.
        InputKey   slot;
        const bool bHasSlot = context._value.empty() ? pInputMap->getDef().tryGetDefaultRebindSlot( def._action, def._binding, slot ) : InputKey::tryParse( context._value, slot );
        if ( bHasSlot == false )
        {
            SW_LOG_WARNING_ID( "UserSettings.KeyBindingActionBinding", "key binding '%#': action '%#' binding '%#' cannot take '%#'", def._id.c_str(), def._action.c_str(), def._binding.c_str(), context._value );
            return false;
        }
        return pInputMap->rebindSlot( def._action, slot, *bindIndex );
    }

    bool UserSettingsEngineHandlers::applyLanguage( const UserSettingApplyParams& context ) const
    {
        if ( _targets._pLocalizationManager == nullptr )
            return true;
        LocalizationSubsystem& localization = *_targets._pLocalizationManager;
        // 빈 값은 "게임 기본 언어"(스키마 주석)다 — 기동 적용은 아직 고른 언어가 없어 그대로 두고, 그 뒤에는 기동 때 고른 언어로 돌아간다.
        // 예전에는 빈 값을 늘 건너뛰어, 다른 언어를 골랐다가 "게임 기본" 으로 돌아와도 언어가 바뀌지 않았다.
        localization.setUserLanguage( context._value ); // 게임을 다시 시작할 때 `initialize` 가 기본 언어를 거치지 않게
        if ( context._value.empty() )
        {
            const string startupLanguage = localization.getStartupLanguage();
            return context._bStartup || startupLanguage.empty() || localization.setCurrentLanguage( startupLanguage );
        }
        if ( localization.hasLanguage( context._value ) == false )
        {
            // 기동 적용은 게임이 언어 팩을 읽기 전이다. 게임이 읽은 뒤의 다시 적용에서 적용된다.
            if ( context._bStartup == false )
                SW_LOG_WARNING_ID( "UserSettings.LanguageNotLoaded", "language '%#' is not loaded", context._value );
            return context._bStartup;
        }
        return localization.setCurrentLanguage( context._value );
    }

    bool UserSettingsEngineHandlers::applyWindowMode( const UserSettingApplyParams& context )
    {
        WindowDisplayMode mode{ WindowDisplayMode::Windowed };
        if ( UserSettingsEngineHandlersInternal::tryParseWindowMode( context._value, mode ) == false )
            return false;
        _displayRequest._mode     = mode;
        _displayRequest._bHasMode = _displayRequest._bHasMode || context._bDefault == false;
        _bDisplayDirty            = _bDisplayDirty || context._bStartup == false;
        return true;
    }

    bool UserSettingsEngineHandlers::applyResolution( const UserSettingApplyParams& context )
    {
        uint32 width{ 0 };
        uint32 height{ 0 };
        if ( UserSettingsEngineHandlersInternal::tryParseResolution( context._value, width, height ) == false )
            return false;
        _displayRequest._width          = width;
        _displayRequest._height         = height;
        _displayRequest._bHasResolution = _displayRequest._bHasResolution || context._bDefault == false;
        _bDisplayDirty                  = _bDisplayDirty || context._bStartup == false;
        return true;
    }

    bool UserSettingsEngineHandlers::applyVSync( const UserSettingApplyParams& context )
    {
        bool bVSync{ false };
        if ( StringUtil::tryParseBool( context._value, bVSync ) == false )
            return false;
        _displayRequest._bVSync    = bVSync;
        _displayRequest._bHasVSync = _displayRequest._bHasVSync || context._bDefault == false;
        _bDisplayDirty             = _bDisplayDirty || context._bStartup == false;
        return true;
    }

    void UserSettingsEngineHandlers::collectLanguages( vector<UserSettingOption>& outListChoice ) const
    {
        outListChoice.clear();
        if ( _targets._pLocalizationManager == nullptr )
            return;
        for ( const string& language : _targets._pLocalizationManager->getAvailableLanguages() )
        {
            UserSettingOption option;
            option._value = language;
            outListChoice.push_back( option );
        }
    }

    void UserSettingsEngineHandlers::collectResolutions( vector<UserSettingOption>& outListChoice )
    {
        outListChoice.clear();
        // 창이 없는 호스트(서버 · 테스트)는 물을 곳이 없다 - 빈 목록이면 스키마의 고정 선택지가 쓰인다(`UserSettingsSubsystem::collectChoicesOf`).
        const GenericWindow* const pWindow = MainWindowSubsystem::findMainWindow();
        if ( pWindow != nullptr )
            refreshResolutions( *pWindow ); // 첫 프레임 전(기동 때 사용자 파일의 값을 대조할 때)만 여기서 읽는다
        for ( const int2& resolution : _listDisplayResolution )
        {
            UserSettingOption option;
            option._value = UserSettingsEngineHandlersInternal::formatResolution( resolution._x, resolution._y );
            outListChoice.push_back( option );
        }
    }

    void UserSettingsEngineHandlers::refreshResolutions( const GenericWindow& window )
    {
        const uint32 generation = window.getMonitorGeneration();
        if ( _bResolutionProbed && _resolutionGeneration == generation )
            return;
        vector<WindowMonitor> listMonitor;
        _listDisplayResolution.clear();
        const WindowMonitor* const pPrimary = window.tryGetMonitors( listMonitor ) ? WindowMonitor::findPrimary( listMonitor ) : nullptr;
        if ( pPrimary != nullptr )
            _listDisplayResolution = pPrimary->_listResolution;
        _resolutionGeneration = generation;
        _bResolutionProbed    = SW_TRUE;
    }

    bool UserSettingsEngineHandlers::isWindowModeName( string_view value )
    {
        WindowDisplayMode mode{ WindowDisplayMode::Windowed };
        return UserSettingsEngineHandlersInternal::tryParseWindowMode( value, mode );
    }

    bool UserSettingsEngineHandlers::isResolutionText( string_view value )
    {
        uint32 width{ 0 };
        uint32 height{ 0 };
        return UserSettingsEngineHandlersInternal::tryParseResolution( value, width, height );
    }
} // namespace sw
