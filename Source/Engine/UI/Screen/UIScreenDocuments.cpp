#include "pch.h"

#include "Engine/UI/Screen/UIScreenDocuments.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Binding/UIBindingManager.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Layout/ScrollPanel.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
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

    unique_ptr<Widget> UIScreenDocuments::instantiate( string_view documentPath, const AssetTagSet& tagOverride, UIScreenDef& outDesc, vector<UIBindingDef>& outListBinding,
                                                       vector<string>& outListStyleSheet )
    {
        unique_ptr<Widget>                                root;
        const expected<shared_ptr<const UIDocumentAsset>> loaded = _pDocumentCache->loadDocument( documentPath, tagOverride );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentNotLoaded", "[UI] Screen document is not loaded: %#", loaded.error() );
            return root;
        }
        const shared_ptr<const UIDocumentAsset>& document = *loaded;
        expected<unique_ptr<Widget>>             built    = ( *document ).instantiate( *_pDocumentCache, tagOverride, outListBinding, 0 ); // 화면 트리의 루트가 된다
        if ( built.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCannotBuilt", "[UI] Screen document cannot be built: %#", built.error() );
            return root;
        }
        root    = std::move( *built );
        outDesc = document->_screenDesc;
        // 스타일 시트: 문서의 것 다음에 조각의 것. 조각은 생성 단계에서 이미 캐시에 올라가 있다.
        const DocumentChain chain = collectDocumentChain( document->_path, tagOverride );
        for ( const string& sheet : chain._listStyleSheet )
        {
            VectorUtil::addUnique( outListStyleSheet, sheet );
        }
        return root;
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

    void UIScreenDocuments::assignDocument( UIScreen& screen, string_view documentPath, vector<UIBindingDef> listBinding, vector<string> listStyleSheet )
    {
        screen._documentPath   = PathUtil::normalizePath( documentPath ).str();
        screen._listBinding    = std::move( listBinding );
        screen._listStyleSheet = std::move( listStyleSheet );
        applyAnimations( screen );
    }

    unique_ptr<UIScreen> UIScreenDocuments::createScreen( string_view documentPath )
    {
        UIScreenDef          desc{};
        vector<UIBindingDef> listBinding{};
        vector<string>       listStyleSheet{};
        unique_ptr<Widget>   root = instantiate( documentPath, AssetTagSet{}, desc, listBinding, listStyleSheet );
        if ( root == nullptr )
            return nullptr;
        unique_ptr<UIScreen> screen = sw::make_unique<UIScreen>( desc, std::move( root ) );
        screen->_handle             = _screens.allocateHandle();
        assignDocument( *screen, documentPath, std::move( listBinding ), std::move( listStyleSheet ) ); // 애니메이션은 등록만 한다 — `Open` 은 스택에 올릴 때(`pushScreen`) 튼다
        _pThemes->rebuildStyleResolver( *screen );
        return screen;
    }

    void UIScreenDocuments::applyAnimations( UIScreen& screen )
    {
        // 애니메이션은 문서의 것을 쓴다(방금 만들었으므로 캐시에 이미 있다).
        screen._animationPlayer.stopAll();
        const expected<shared_ptr<const UIDocumentAsset>> document = _pDocumentCache->loadDocument( screen._documentPath, screen._assetTagOverride );
        screen._animationPlayer.setAnimations( document.has_value() ? ( *document )->_listAnimation : vector<UIAnimation>{} );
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
        _pThemes->rebuildStyleResolver( screen );
        return true;
    }

    void UIScreenDocuments::registerExternalScreen( UIScreen& screen )
    {
        if ( screen.getHandle() == kInvalidUIScreenHandle )
            screen._handle = _screens.allocateHandle(); // 코드로 지은 화면(`createScreen` 밖)에도 핸들을 낸다 — 스택 밖 화면 소유자의 열쇠가 된다
        (void)VectorUtil::addUnique( _listExternalScreen, &screen );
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
        UIScreenDef          desc{};
        vector<UIBindingDef> listBinding{};
        vector<string>       listStyleSheet{};
        unique_ptr<Widget>   root = instantiate( screen._documentPath, screen._assetTagOverride, desc, listBinding, listStyleSheet );
        if ( root == nullptr )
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

        tree.setRoot( std::move( root ) );
        screen._listBinding    = std::move( listBinding );
        screen._listStyleSheet = std::move( listStyleSheet );
        screen._lastFocused    = kInvalidWidgetID;
        // 뷰모델은 화면이 그대로 가진다. 식이 새 위젯 번호를 가리키므로 다음 바인딩 단계가 다시 연결하고 모든 필드를 쓴다.
        screen._bindingManager->markRebind();
        screen.onTreeRebuilt();
        applyAnimations( screen ); // 고친 문서의 애니메이션을 등록한다. 재생 중이던 것(닫기 포함)은 멈춘다
        _pThemes->rebuildStyleResolver( screen );
        // 스크롤 오프셋은 내용 크기 안으로 제한되므로, 새 트리를 지금 한 번 측정해 배치한 뒤에 복원한다.
        if ( screen._styleResolver != nullptr )
            (void)UIStylePass::update( tree, *screen._styleResolver, input.getInputMode() == UIInputMode::Navigation );
        (void)UILayoutPass::update( tree, _ui.makeLayoutContext() );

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
                _pThemes->rebuildStyleResolver( *pScreen );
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
            _pThemes->rebuildStyleResolver( *pScreen );
        }
    }
} // namespace sw
