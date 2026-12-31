#include "pch.h"

#include "Engine/UI/Screen/UIScreenDocuments.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/UI/Animation/UIAnimation.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UITreeUpdate.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    namespace
    {
        /** @brief 시트를 캐시에서 읽어 덧붙입니다(변형 @p tagOverride — 빈 집합이면 엔진 판. 읽지 못한 것은 오류를 남기고 제외합니다). 테마는 에셋 참조, 문서는 경로로 시트를 적는다. */
        template <typename TPath>
        void appendStyleSheets( UIDocumentCacheSubsystem& cache, const vector<TPath>& listPath, const AssetTagSet& tagOverride, vector<shared_ptr<const UIStyleSheetAsset>>& inoutListSheet )
        {
            for ( const TPath& path : listPath )
            {
                const expected<shared_ptr<const UIStyleSheetAsset>> sheet = cache.loadStyleSheet( path, tagOverride );
                if ( sheet.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "UIScreenDocuments.StyleSheetNotLoaded", "[UI] Style sheet is not loaded: %#", sheet.error() );
                    continue;
                }
                inoutListSheet.push_back( *sheet );
            }
        }
    } // namespace

    UIScreenContent::UIScreenContent()                                   = default;
    UIScreenContent::~UIScreenContent()                                  = default;
    UIScreenContent::UIScreenContent( UIScreenContent&& other ) noexcept = default;

    UIScreenBuild::UIScreenBuild( UIScreenDocuments& documents, string_view documentPath, const AssetTagSet& tagOverride )
        : _pDocuments{ &documents }
        , _documentPath{ documentPath }
        , _tagOverride{ tagOverride }
        , _pDocument{}
        , _pTreeBuild{}
        , _content{}
    {
        documents._listBuild.push_back( this );
    }

    UIScreenBuild::~UIScreenBuild()
    {
        if ( _pDocuments == nullptr )
            return;
        (void)VectorUtil::removeIf( _pDocuments->_listBuild, [this]( const UIScreenBuild* pBuild )
        { return pBuild == this; } );
    }

    bool UIScreenBuild::step()
    {
        if ( _pDocuments == nullptr || _content.has_value() )
            return false;
        UIDocumentCacheSubsystem& cache = *_pDocuments->_pDocumentCache;
        if ( _pTreeBuild == nullptr )
        {
            const expected<shared_ptr<const UIDocumentAsset>> loaded = cache.loadDocument( _documentPath, _tagOverride );
            if ( loaded.has_value() == false )
            {
                SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentNotLoaded", "[UI] Screen document is not loaded: %#", loaded.error() );
                return false;
            }
            _pDocument  = *loaded;
            _pTreeBuild = make_unique<UIDocumentBuild>( *_pDocument, cache, _tagOverride, 0 ); // 화면 트리의 루트가 된다
            return true;
        }
        if ( _pTreeBuild->isFinished() == false )
        {
            const expected<void> built = _pTreeBuild->step();
            if ( built.has_value() == false )
                SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCannotBuilt", "[UI] Screen document cannot be built: %#", built.error() );
            return built.has_value();
        }
        UIScreenContent& content  = _content.emplace();
        content._root             = _pTreeBuild->takeRoot( content._listBinding );
        content._desc             = _pDocument->_screenDesc;
        content._documentPath     = PathUtil::normalizePath( _documentPath ).str();
        content._assetTagOverride = _tagOverride;
        // 스타일 시트: 문서의 것 다음에 조각의 것. 조각은 생성 단계에서 이미 캐시에 올라가 있다.
        content._listStyleSheet = cache.collectDocumentChain( _pDocument->_path, _tagOverride )._listStyleSheet;
        content._listAnimation  = _pDocument->_listAnimation;
        return false;
    }

    optional<UIScreenContent> UIScreenBuild::takeContent()
    {
        optional<UIScreenContent> content = std::move( _content );
        restart();
        return content;
    }

    void UIScreenBuild::restart()
    {
        _content.reset();
        _pTreeBuild.reset();
        _pDocument.reset();
    }

    UIScreenDocuments::UIScreenDocuments( UISubsystem& ui, UIScreenStack& screens )
        : _ui{ ui }
        , _screens{ screens }
        , _pDocumentCache{ nullptr }
        , _pThemes{ nullptr }
        , _listExternalScreen{}
        , _listBuild{}
        , _documentReloadedSubscription{}
        , _styleSheetReloadedSubscription{}
        , _widgetSkinChangedSubscription{}
        , _themeChangedSubscription{}
    {
    }

    UIScreenDocuments::~UIScreenDocuments() = default;

    void UIScreenDocuments::bind( UIDocumentCacheSubsystem& documents, UIWidgetSkinSubsystem& widgetSkin, UIThemeSubsystem& themes )
    {
        _pDocumentCache                 = &documents;
        _pThemes                        = &themes;
        _documentReloadedSubscription   = documents.onDocumentReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UIScreenDocuments::onDocumentReloaded, this ) );
        _styleSheetReloadedSubscription = documents.onStyleSheetReloaded().add( SW_DELEGATE_METHOD( UIAssetReloadedDelegate, &UIScreenDocuments::onStyleSheetReloaded, this ) );
        _widgetSkinChangedSubscription  = widgetSkin.onSkinChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UIScreenDocuments::onWidgetSkinChanged, this ) );
        _themeChangedSubscription       = themes.onThemeChanged().add( SW_DELEGATE_METHOD( Delegate<void()>, &UIScreenDocuments::onThemeChanged, this ) );
    }

    void UIScreenDocuments::unbind()
    {
        _documentReloadedSubscription.reset();
        _styleSheetReloadedSubscription.reset();
        _widgetSkinChangedSubscription.reset();
        _themeChangedSubscription.reset();
        _listExternalScreen.clear();
        restartBuilds();
        for ( UIScreenBuild* const pBuild : _listBuild )
        {
            pBuild->_pDocuments = nullptr;
        }
        _listBuild.clear();
        _pDocumentCache = nullptr;
        _pThemes        = nullptr;
    }

    optional<UIScreenContent> UIScreenDocuments::instantiate( string_view documentPath, const AssetTagSet& tagOverride )
    {
        UIScreenBuild build{ *this, documentPath, tagOverride };
        bool          bPending = true;
        while ( bPending )
        {
            bPending = build.step();
        }
        return build.takeContent();
    }

    void UIScreenDocuments::restartBuilds()
    {
        for ( UIScreenBuild* const pBuild : _listBuild )
        {
            pBuild->restart();
        }
    }

    void UIScreenDocuments::applyStyle( UIScreen& screen )
    {
        _ui.completePaint(); // 그리기가 트리를 읽는다 — 게임이 테마를 바꾸는 길은 UI 갱신 밖에서 온다
        vector<shared_ptr<const UIStyleSheetAsset>> listSheet;
        const UIThemeDef* const                     pTheme = _pThemes->findTheme( screen._themeOverride );
        if ( pTheme != nullptr )
            appendStyleSheets( *_pDocumentCache, pTheme->_listStyleSheet, screen._assetTagOverride, listSheet );
        appendStyleSheets( *_pDocumentCache, screen._listStyleSheet, screen._assetTagOverride, listSheet );
        screen.setStyleSheets( std::move( listSheet ) );
    }

    bool UIScreenDocuments::isDocumentUsing( const UIScreen& screen, string_view usedPath ) const
    {
        const UIDocumentCacheSubsystem::DocumentChain chain = _pDocumentCache->collectDocumentChain( screen._documentPath, screen._assetTagOverride );
        return VectorUtil::contains( chain._listDocument, string( usedPath ) );
    }

    bool UIScreenDocuments::setAssetTagOverride( UIScreen& screen, const AssetTagSet& tagOverride )
    {
        if ( screen._assetTagOverride == tagOverride )
            return false;
        screen._assetTagOverride = tagOverride;
        // 문서가 없는 화면(코드로 만든 것)은 다시 지을 것이 없다 — 태그만 든다.
        return screen._documentPath.empty() == false && rebuildScreen( screen );
    }

    bool UIScreenDocuments::setThemeOverride( UIScreen& screen, const hashed_string& theme )
    {
        if ( screen._themeOverride == theme )
            return false;
        screen._themeOverride = theme;
        applyStyle( screen );
        return true;
    }

    void UIScreenDocuments::registerExternalScreen( UIScreen& screen )
    {
        SW_ASSERT( screen.getHandle() == kInvalidUIScreenHandle ); // 한 화면을 두 번 걸거나 스택 화면을 걸지 않는다
        screen._handle = _screens.allocateHandle();
        applyStyle( screen );
        _listExternalScreen.push_back( &screen );
    }

    void UIScreenDocuments::unregisterExternalScreen( const UIScreen& screen )
    {
        (void)VectorUtil::removeIf( _listExternalScreen, [&screen]( const UIScreen* pScreen )
        { return pScreen == &screen; } );
    }

    vector<UIScreen*> UIScreenDocuments::collectScreens() const
    {
        vector<UIScreen*> listScreen;
        listScreen.reserve( _screens.getScreens().size() + _listExternalScreen.size() );
        for ( const unique_ptr<UIScreen>& screen : _screens.getScreens() )
        {
            listScreen.push_back( screen.get() );
        }
        for ( UIScreen* pScreen : _listExternalScreen )
        {
            listScreen.push_back( pScreen );
        }
        return listScreen;
    }

    bool UIScreenDocuments::rebuildScreen( UIScreen& screen )
    {
        optional<UIScreenContent> content = instantiate( screen._documentPath, screen._assetTagOverride );
        if ( content.has_value() == false )
            return false; // 기존 트리를 유지한다. 오류는 instantiate 가 남겼다

        // 이름으로 이어 갈 것: 포커스 위젯, 덮였을 때의 포커스, 스크롤 오프셋.
        UIInputRouter&        input         = _ui.getInputRouter();
        UIFocusManager&       focus         = input.getFocusManager();
        WidgetTree&           tree          = screen.getTree();
        const bool            bHadFocus     = focus.findFocusedTree() == &tree;
        const Widget*         pFocused      = bHadFocus ? tree.findWidgetByID( focus.getFocusedWidget() ) : nullptr;
        const Widget*         pLastFocused  = tree.findWidgetByID( screen._lastFocused );
        const hashed_string   focusedName   = pFocused != nullptr ? pFocused->getName() : hashed_string{};
        const hashed_string   lastFocusName = pLastFocused != nullptr ? pLastFocused->getName() : hashed_string{};
        vector<Widget*>       listOldWidget;
        vector<hashed_string> listScrollName;
        vector<float2>        listScrollOffset;
        tree.collectWidgetsInDocumentOrder( listOldWidget );
        for ( const Widget* pWidget : listOldWidget )
        {
            const ScrollPanel* pScroll = TypeCastUtil::castTo<const ScrollPanel>( pWidget );
            if ( pScroll == nullptr || pWidget->getName().empty() )
                continue;
            listScrollName.push_back( pWidget->getName() );
            listScrollOffset.push_back( pScroll->getScrollOffset() );
        }

        screen.rebuildTree( std::move( *content ) );
        applyStyle( screen );
        // 스크롤 오프셋은 내용 크기 안으로 제한되므로, 새 트리를 지금 한 번 측정해 배치한 뒤에 복원한다.
        UITreeUpdate treeUpdate{};
        treeUpdate._pStyleResolver  = screen.findStyleResolver();
        treeUpdate._bNavigationMode = input.getInputMode() == UIInputMode::Navigation ? SW_TRUE : SW_FALSE;
        (void)treeUpdate.update( tree, _ui.makeLayoutContext() );

        for ( size_t index = 0; index < listScrollName.size(); ++index )
        {
            ScrollPanel* pScroll = tree.findWidget<ScrollPanel>( listScrollName[index] );
            if ( pScroll != nullptr )
                pScroll->setScrollOffset( listScrollOffset[index] );
        }
        const Widget* pNewLast = lastFocusName.empty() ? nullptr : tree.findWidgetByName( lastFocusName );
        if ( pNewLast != nullptr )
            screen._lastFocused = pNewLast->getID();
        if ( bHadFocus )
        {
            const Widget* pNewFocus = focusedName.empty() ? nullptr : tree.findWidgetByName( focusedName );
            if ( pNewFocus == nullptr || focus.setFocus( tree, pNewFocus->getID() ) == false )
                input.restoreFocus( screen );
        }
        return true;
    }

    void UIScreenDocuments::onDocumentReloaded( string_view documentPath )
    {
        restartBuilds(); // 짓던 것이 그 문서를 쓰는지 가리지 않는다 — 짓는 시간은 몇 프레임이고 다시 짓는 값이 작다
        uint32 rebuiltCount = 0;
        for ( UIScreen* pScreen : collectScreens() )
        {
            if ( pScreen->_documentPath.empty() || isDocumentUsing( *pScreen, documentPath ) == false )
                continue;
            if ( rebuildScreen( *pScreen ) )
                ++rebuiltCount;
        }
        if ( rebuiltCount > 0 )
            SW_LOG_INFO_ID( "UISubsystem.ReloadedScreen", "[UI] Reloaded %# screen(s) for %#", rebuiltCount, documentPath );
    }

    void UIScreenDocuments::onStyleSheetReloaded( string_view sheetPath )
    {
        // 스타일 세트는 테마 시트와 문서 시트를 모두 가진다. 그 경로의 시트를 가진 화면만 새 시트로 다시 적용한다.
        for ( UIScreen* pScreen : collectScreens() )
        {
            if ( pScreen->_styleResolver == nullptr )
                continue;
            bool bUses = false;
            for ( const shared_ptr<const UIStyleSheetAsset>& sheet : pScreen->_styleResolver->getSheets() )
            {
                bUses = bUses || ( sheet != nullptr && sheet->_path == sheetPath );
            }
            if ( bUses )
                applyStyle( *pScreen );
        }
    }

    void UIScreenDocuments::onWidgetSkinChanged()
    {
        restartBuilds();
        for ( UIScreen* pScreen : collectScreens() )
        {
            if ( pScreen->_documentPath.empty() == false )
                (void)rebuildScreen( *pScreen ); // 못 지으면 오류를 남기고 옛 트리를 쓴다
        }
    }

    void UIScreenDocuments::onThemeChanged()
    {
        for ( UIScreen* pScreen : collectScreens() )
        {
            applyStyle( *pScreen );
        }
    }
} // namespace sw
