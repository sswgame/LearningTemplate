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
        struct UIScreenDocumentsInternal
        {
            /** @brief 시트를 캐시에서 읽어 덧붙입니다(변형 @p tagOverride — 빈 집합이면 엔진 판. 읽지 못한 것은 오류를 남기고 제외합니다). 테마는 에셋 참조, 문서는 경로로 시트를 적는다. */
            template <typename TPath>
            static void appendStyleSheets( UIDocumentCacheSubsystem& cache, const vector<TPath>& listPath, const AssetTagSet& tagOverride, vector<shared_ptr<const UIStyleSheetAsset>>& inoutListSheet )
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
        };
    } // namespace

    UIScreenContent::UIScreenContent()                                   = default;
    UIScreenContent::~UIScreenContent()                                  = default;
    UIScreenContent::UIScreenContent( UIScreenContent&& other ) noexcept = default;

    /** @brief 문서 하나와 그것이 끼운 조각 문서 연쇄입니다(`collectDocumentChain`). */
    struct UIScreenDocuments::DocumentChain
    {
        vector<string> _listDocument;   ///< 문서 경로(너비 우선, 읽지 못한 문서의 경로도 든다)
        vector<string> _listStyleSheet; ///< 읽은 문서의 스타일 시트 경로(문서의 것 다음에 조각의 것)
    };

    UIScreenDocuments::UIScreenDocuments( UISubsystem& ui, UIScreenStack& screens )
        : _ui{ ui }
        , _screens{ screens }
        , _pDocumentCache{ nullptr }
        , _pThemes{ nullptr }
        , _listExternalScreen{}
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
        _pDocumentCache = nullptr;
        _pThemes        = nullptr;
    }

    optional<UIScreenContent> UIScreenDocuments::instantiate( string_view documentPath, const AssetTagSet& tagOverride )
    {
        const expected<shared_ptr<const UIDocumentAsset>> loaded = _pDocumentCache->loadDocument( documentPath, tagOverride );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentNotLoaded", "[UI] Screen document is not loaded: %#", loaded.error() );
            return nullopt;
        }
        const shared_ptr<const UIDocumentAsset>& document = *loaded;
        UIScreenContent                          content{};
        expected<unique_ptr<Widget>>             built = ( *document ).instantiate( *_pDocumentCache, tagOverride, content._listBinding, 0 ); // 화면 트리의 루트가 된다
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCannotBuilt", "[UI] Screen document cannot be built: %#", built.error() );
            return nullopt;
        }
        content._desc         = document->_screenDesc;
        content._root         = std::move( *built );
        content._documentPath = PathUtil::normalizePath( documentPath ).str();
        // 스타일 시트: 문서의 것 다음에 조각의 것. 조각은 생성 단계에서 이미 캐시에 올라가 있다.
        content._listStyleSheet = collectDocumentChain( document->_path, tagOverride )._listStyleSheet;
        content._listAnimation  = document->_listAnimation;
        return content;
    }

    UIScreenDocuments::DocumentChain UIScreenDocuments::collectDocumentChain( string_view rootPath, const AssetTagSet& tagOverride ) const
    {
        DocumentChain chain{};
        chain._listDocument.push_back( string( rootPath ) );
        for ( size_t index = 0; index < chain._listDocument.size(); ++index )
        {
            const expected<shared_ptr<const UIDocumentAsset>> document = _pDocumentCache->loadDocument( chain._listDocument[index], tagOverride );
            if ( document.has_value() == false )
                continue;
            for ( const string& sheet : ( *document )->_listStyleSheet )
            {
                VectorUtil::addUnique( chain._listStyleSheet, sheet );
            }
            for ( const string& fragment : ( *document )->_listFragment )
            {
                VectorUtil::addUnique( chain._listDocument, fragment );
            }
        }
        return chain;
    }

    void UIScreenDocuments::applyStyle( UIScreen& screen )
    {
        _ui.completePaint(); // 그리기가 트리를 읽는다 — 게임이 테마를 바꾸는 길은 UI 갱신 밖에서 온다
        vector<shared_ptr<const UIStyleSheetAsset>> listSheet;
        const UIThemeDef* const                     pTheme = _pThemes->findTheme( screen._themeOverride );
        if ( pTheme != nullptr )
            UIScreenDocumentsInternal::appendStyleSheets( *_pDocumentCache, pTheme->_listStyleSheet, screen._assetTagOverride, listSheet );
        UIScreenDocumentsInternal::appendStyleSheets( *_pDocumentCache, screen._listStyleSheet, screen._assetTagOverride, listSheet );
        screen.setStyleSheets( std::move( listSheet ) );
    }

    bool UIScreenDocuments::isDocumentUsing( const UIScreen& screen, string_view usedPath ) const
    {
        const DocumentChain chain = collectDocumentChain( screen._documentPath, screen._assetTagOverride );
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
