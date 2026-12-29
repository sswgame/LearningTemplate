#include "pch.h"

#include "Engine/UI/Style/UIThemeSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsVariables.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/WidgetTree/Widget.h"

namespace sw
{
    bool UIThemeCatalog::loadFromAsset( const AssetID& assetID )
    {
        const string_view assetPath = assetID.view();
        if ( ReflectedXMLFile::loadDesc( assetID, *this ) == false )
        {
            SW_LOG_ERROR_ID( "UITheme.UIThemeCatalogCould", "[UI] UI theme catalog could not be read or holds unknown keys: %#", assetPath );
            return false;
        }
        return true;
    }

    const UIThemeDef* UIThemeCatalog::findTheme( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&UIThemeDef::_name>( _listTheme, name );
    }

    /** @brief UI 테마 카탈로그 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( UIThemes, AssetTypeDesc::makeDataFile( "uithemes", AssetTypeDesc::PathRule{ {}, {}, "ui_themes.xml" }, AssetTypeLoader::of<UIThemeCatalog>() ) );

    namespace
    {
        /** @brief 시트를 캐시에서 읽습니다(변형 @p tagOverride — 빈 집합이면 엔진 판. 읽지 못한 것은 오류를 남기고 제외합니다). */
        template <typename TPath>
        void appendStyleSheets( UIDocumentCacheSubsystem& styleSheetCache, const vector<TPath>& listPath, const AssetTagSet& tagOverride, vector<shared_ptr<const UIStyleSheetAsset>>& inoutListSheet )
        {
            for ( const TPath& path : listPath )
            {
                const expected<shared_ptr<const UIStyleSheetAsset>> sheet = styleSheetCache.loadStyleSheet( path, tagOverride );
                if ( sheet.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "UIThemeSubsystem.StyleSheetNotLoaded", "[UI] Style sheet is not loaded: %#", sheet.error() );
                    continue;
                }
                inoutListSheet.push_back( *sheet );
            }
        }
    } // namespace

    UIThemeSubsystem::UIThemeSubsystem()
        : _catalog{}
        , _themeName{}
        , _gameTheme{}
        , _setting{}
        , _pStyleSheets{ nullptr }
        , _onThemeChanged{}
    {
    }

    UIThemeSubsystem::~UIThemeSubsystem() = default;

    SubsystemInitResult UIThemeSubsystem::initializeSubsystem()
    {
        _pStyleSheets = &engine::EngineScopeUtil::getSubsystem<UIDocumentCacheSubsystem>();
        // 테마 목록은 팩 설정(`_uiThemes`, 필수)이 가리킨다. 모르는 키는 기동 오류다(배율 규칙과 같다).
        UIThemeCatalog themes{};
        if ( themes.loadFromAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<PackEngineSettings>()._uiThemes.get() } ) == false )
            return SubsystemInitResult::Failed;
        setCatalog( themes );
        return SubsystemInitResult::Succeeded;
    }

    void UIThemeSubsystem::shutdownSubsystem()
    {
        _catalog   = UIThemeCatalog{};
        _themeName = hashed_string{};
        _gameTheme = hashed_string{};
        _setting.clear();
        _pStyleSheets = nullptr;
    }

    span<const utf8* const> UIThemeSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { PackEngineSettingsSubsystem::kSubsystemName, UIDocumentCacheSubsystem::kSubsystemName, UserSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void UIThemeSubsystem::setCatalog( const UIThemeCatalog& catalog )
    {
        _catalog = catalog;
        _setting = gv_uiTheme.get();
        // 사용자 설정(gv_uiTheme)의 테마가 목록에 있으면 그것을, 없으면 목록의 기본 테마를 쓴다. 테마를 두지 않은 게임 목록에서는 설정 값이 조용히 기본 테마가 된다.
        const hashed_string theme = findEffectiveTheme();
        if ( theme.empty() == false && setTheme( theme ) == false ) // 목록에 없을 수 있는 것은 기본 테마뿐이다
            SW_LOG_ERROR_ID( "UIThemeSubsystem.DefaultUIThemeNot", "[UI] Default UI theme '%#' is not in the theme catalog", theme.c_str() );
    }

    hashed_string UIThemeSubsystem::findEffectiveTheme() const
    {
        const hashed_string settingTheme = findSettingTheme();
        if ( settingTheme.empty() == false && settingTheme != _catalog._defaultTheme )
            return settingTheme;
        if ( _gameTheme.empty() == false && _catalog.findTheme( _gameTheme ) != nullptr )
            return _gameTheme;
        return _catalog._defaultTheme;
    }

    bool UIThemeSubsystem::setGameTheme( const hashed_string& name )
    {
        if ( name.empty() == false && _catalog.findTheme( name ) == nullptr )
        {
            SW_LOG_ERROR_ID( "UIThemeSubsystem.UnknownGameTheme", "[UI] 게임이 고른 UI 테마 '%#' 가 테마 목록에 없습니다", name.c_str() );
            return false;
        }
        _gameTheme                = name;
        const hashed_string theme = findEffectiveTheme();
        if ( theme == _themeName )
            return true;
        _themeName = theme; // 기본 테마가 없는 목록에서 풀면 빈 이름(문서 시트만)이다
        _onThemeChanged.broadcast();
        return true;
    }

    hashed_string UIThemeSubsystem::findSettingTheme() const
    {
        if ( _setting.empty() || _catalog.findTheme( hashed_string( _setting ) ) == nullptr )
            return hashed_string{};
        return hashed_string( _setting );
    }

    bool UIThemeSubsystem::setTheme( const hashed_string& name )
    {
        if ( _catalog.findTheme( name ) == nullptr )
        {
            SW_LOG_ERROR_ID( "UIThemeSubsystem.UnknownUITheme", "[UI] Unknown UI theme '%#'", name.c_str() );
            return false;
        }
        _themeName = name;
        _onThemeChanged.broadcast();
        return true;
    }

    void UIThemeSubsystem::syncSetting()
    {
        // 실행 중에 바꾼 값: 모르는 이름이면 setTheme 이 경고하고 지금 테마를 유지한다(게임 테마 목록에 그 이름이 없는 경우).
        if ( gv_uiTheme.equals( _setting ) ) // 프레임마다 부른다 — 같을 때는 사본을 만들지 않는다
            return;
        const string setting = gv_uiTheme.get();
        _setting             = setting;
        if ( setting.empty() || _catalog._listTheme.empty() )
            return;
        (void)setTheme( findSettingTheme().empty() ? hashed_string( setting ) : findEffectiveTheme() );
    }

    const UIThemeDef* UIThemeSubsystem::findTheme( const hashed_string& themeName ) const
    {
        const hashed_string& theme = themeName.empty() ? _themeName : themeName;
        return theme.empty() ? nullptr : _catalog.findTheme( theme );
    }

    void UIThemeSubsystem::rebuildStyleResolver( UIScreen& screen ) const
    {
        UIDocumentCacheSubsystem&                   styleSheetCache = *_pStyleSheets;
        vector<shared_ptr<const UIStyleSheetAsset>> listSheet;
        const UIThemeDef*                           pTheme = findTheme( screen._themeOverride );
        if ( pTheme != nullptr )
            appendStyleSheets( styleSheetCache, pTheme->_listStyleSheet, screen._assetTagOverride, listSheet );
        appendStyleSheets( styleSheetCache, screen._listStyleSheet, screen._assetTagOverride, listSheet );
        if ( screen._styleResolver == nullptr )
            screen._styleResolver = make_unique<UIStyleResolver>();
        screen._styleResolver->setSheets( std::move( listSheet ) );
        // 트리 전체를 다시 맞춘다. 루트의 Style 은 계산이 바뀐 만큼 자손으로 내려가며, 규칙이 바뀌었으므로 자손도 모두 표시한다.
        vector<Widget*> listWidget;
        screen.getTree().collectWidgetsInDocumentOrder( listWidget );
        for ( Widget* pWidget : listWidget )
        {
            pWidget->invalidate( WidgetDirty::Style );
        }
    }

    // 테마 — 화면 스택과 오프스크린 화면이 같이 본다.
    SW_ENGINE_SUBSYSTEM_SLOT( UIThemeSubsystem );
    SW_ENGINE_SUBSYSTEM( UIThemeSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
