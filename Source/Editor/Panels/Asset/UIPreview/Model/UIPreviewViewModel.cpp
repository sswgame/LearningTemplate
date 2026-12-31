#include "pch.h"

#include "Editor/Panels/Asset/UIPreview/Model/UIPreviewViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/UndoRecorder.h"
#include "Editor/Panels/Asset/UIPreview/Model/UIOffscreenScreensSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Animation/UIAnimationPlayer.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/GridPanel.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetNavigation.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <utility>

namespace sw::editor
{
    /** @brief 지운 위젯을 되돌리기 항목 둘(지우기를 되돌리기 · 다시 하기)이 나눠 보관하고 있는 상자입니다. */
    struct UIPreviewViewModel::RemovedWidget
    {
        unique_ptr<Widget> _pWidget{};
    };

    const DataPath& UIPreviewViewModel::getDefaultDocument()
    {
        return editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._uiPreviewDocument;
    }

    UIPreviewViewModel::UIPreviewViewModel( CommandStack& documentStack )
        : _pUndoRecorder{ make_unique<UndoRecorder>( documentStack ) }
        , _onDirtyChanged{}
        , _onTargetReleasing{}
        , _listRow{}
        , _pRowTree{ nullptr }
        , _rowTreeGeneration{ 0 }
        , _listLanguage{}
        , _listBaseline{}
        , _pendingPropertyEdit{}
        , _listPaletteType{}
        , _paletteType{}
        , _openedDocument{}
        , _targetPath{}
        , _nextTargetPath{}
        , _listWatchWidget{}
        , _error{}
        , _language{}
        , _viewParams{}
        , _readJob{}
        , _animation{}
        , _pointer{}
        , _viewport{}
        , _pointerTracker{}
        , _focus{}
        , _pLocalization{}
        , _watchValues{}
        , _screen{ kInvalidUIScreenHandle }
        , _selected{ kInvalidWidgetID }
        , _seenRootID{ kInvalidWidgetID }
        , _baselineWidget{ kInvalidWidgetID }
        , _selectedOrdinal{}
        , _generation{ 0 }
        , _gameTextRevision{ 0 }
        , _languageIndex{ 0 }
        , _paletteGeneration{ 0 }
        , _slotEditCount{ 0 }
        , _bInteract{ SW_FALSE }
        , _bNavigationMode{ SW_FALSE }
        , _bMutated{ SW_FALSE }
        , _bApplyLocalization{ SW_FALSE }
        , _bAwaitReload{ SW_FALSE }
        , _bReloadedAfterSave{ false }
    {
    }

    // 쌓인 되돌리기 항목은 모델을 `this` 로 쥔다. 모델이 든 기록기(`_pUndoRecorder`)가 사라지며 자기 항목을 스택에서 빼므로 사라진 모델을 부르지 않는다.
    UIPreviewViewModel::~UIPreviewViewModel() = default;

    void UIPreviewViewModel::setDirty( bool bDirty )
    {
        if ( _onDirtyChanged.isBound() )
            _onDirtyChanged( bDirty );
    }

    void UIPreviewViewModel::notifyTargetReleasing()
    {
        if ( _onTargetReleasing.isBound() )
            _onTargetReleasing();
    }

    bool UIPreviewViewModel::prepareRead( string_view path )
    {
        UIDocumentCacheSubsystem* const pDocuments = editor::EditorSubsystem::findSubsystem<UIDocumentCacheSubsystem>();
        const bool                      bCanBuild  = isUIRunning() && pDocuments != nullptr;
        if ( path.empty() || bCanBuild == false )
            return true; // 읽을 것이 없거나 읽어도 짓지 못한다(창이 그 까닭을 보인다)
        ReadRequest request{};
        request._path                  = path;
        request._resolutionTable       = getResolutionTableID();
        request._uiScale               = findUISystem()->getScaleSettings();
        request._viewParams            = _viewParams;
        request._pDocuments            = pDocuments;
        const UIThemeDef* const pTheme = getThemeController().findTheme( _viewParams.getTheme() );
        if ( pTheme != nullptr )
        {
            for ( const AssetRef<UIStyleSheetAsset>& sheet : pTheme->_listStyleSheet )
            {
                request._listThemeSheet.push_back( string{ string_view{ sheet } } );
            }
        }
        const PreparedRead* const pRead = _readJob.prepare<&UIPreviewViewModel::readInBackground>( "Editor.UIPreview.Read", std::move( request ) );
        if ( pRead == nullptr )
            return false;
        if ( _viewParams.isResolutionTableAttempted() == false )
            _viewParams = pRead->_viewParams; // 표를 읽기 앞에는 보기 설정을 고칠 자리(도구 막대)가 그려지지 않았다
        _readJob.discard();                   // 문서는 캐시에 있다 — 남기면 같은 문서를 다시 열 때 읽지 않은 것을 읽었다고 답한다
        return true;
    }

    optional<UIPreviewViewModel::PreparedRead> UIPreviewViewModel::readInBackground( const ReadRequest& request, const StopToken& stopToken )
    {
        PreparedRead read{ request._path, request._viewParams };
        read._viewParams.loadResolutionTable( request._resolutionTable );
        const UIResolutionPreset* const pResolution = read._viewParams.findResolution();
        if ( pResolution == nullptr )
            return read; // 견본이 없으면 미리보기를 세우지 않는다(`syncPreview` 가 알린다)
        // `UIOffscreenScreensSubsystem::open` 이 고르는 변형과 같은 태그다. 읽지 못한 것은 캐시에 남지 않아 짓기가 다시 읽고 오류를 남긴다.
        const UIViewport          viewport   = read._viewParams.makeViewport( request._uiScale, *pResolution );
        const AssetTagSet         screenTags = request._uiScale.makeScreenTags( viewport ).value_or( AssetTagSet{} );
        UIDocumentCacheSubsystem& documents  = *request._pDocuments;
        vector<string>            listSheet  = documents.collectDocumentChain( request._path, screenTags )._listStyleSheet;
        listSheet.insert( listSheet.end(), request._listThemeSheet.begin(), request._listThemeSheet.end() );
        for ( const string& sheet : listSheet )
        {
            if ( stopToken.isStopRequested() )
                return nullopt;
            (void)documents.loadStyleSheet( sheet, screenTags );
        }
        return read;
    }

    AssetID UIPreviewViewModel::getResolutionTableID()
    {
        return AssetID{ editor::EditorSubsystem::getSubsystem<const EditorDefaultAssets>()._uiResolutionPresets.get() };
    }

    const UIResolutionPreset* UIPreviewViewModel::loadSelectedResolution()
    {
        if ( _viewParams.isResolutionTableAttempted() == false )
            _viewParams.loadResolutionTable( getResolutionTableID() ); // 미리 읽지 않고 바로 연 길(다시 읽기)이다
        return _viewParams.findResolution();
    }

    void UIPreviewViewModel::openDocument()
    {
        closePreview(); // 같은 문서여도 다시 짓는다(다시 읽기)
        _error.clear();
    }

    void UIPreviewViewModel::closePreview()
    {
        // 닫힐 때는 오프스크린 화면 서비스가 먼저 내려갔을 수 있다(소멸자 · 종료) — 풀 화면이 이미 사라진 것이라 오류가 아니다.
        UIOffscreenScreensSubsystem* pOffscreen = editor::EditorSubsystem::findSubsystem<UIOffscreenScreensSubsystem>(); // 종료 순서에 따라 이미 없을 수 있다
        if ( pOffscreen != nullptr && _screen != kInvalidUIScreenHandle )
            pOffscreen->remove( _screen ); // 호버 · 잡기 · 포커스는 트리 소멸자가 끊는다
        _screen = kInvalidUIScreenHandle;
        _openedDocument.clear();
        _targetPath.clear();
        _selected           = kInvalidWidgetID;
        _selectedOrdinal    = nullopt;
        _seenRootID         = kInvalidWidgetID;
        _baselineWidget     = kInvalidWidgetID;
        _bMutated           = SW_FALSE;
        _bNavigationMode    = SW_FALSE;
        _bApplyLocalization = SW_TRUE;
        _bAwaitReload       = SW_FALSE; // 닫은 화면의 저장을 기다리지 않는다 - 새 화면의 핫 리로드를 "저장 뒤 다시 읽음" 으로 세지 않게
        _animation.resetPlayback();     // 재생기는 화면과 함께 사라졌다 - 멈춤 표시만 남지 않게
        _pointerTracker.reset();
        // 새 화면의 트리가 같은 주소 · 같은 구조 세대로 올 수 있다(세대는 트리마다 1 부터다) — 주소로 비교하는 행 캐시가 옛 문서의 줄을 보이지 않게 비운다.
        _listRow.clear();
        _pRowTree          = nullptr;
        _rowTreeGeneration = 0;
        ++_generation;
        _listBaseline.clear();
        _pendingPropertyEdit = nullopt; // 닫은 화면의 구간이다 — 새 화면에 쓰지 않는다
        setDirty( false );
    }

    void UIPreviewViewModel::shutdown()
    {
        closePreview();
        _pLocalization.reset(); // 화면을 닫은 뒤에 놓는다(화면이 관리자를 가리킨다)
        _watchValues = WatchValues{};
    }

    bool UIPreviewViewModel::isUIRunning()
    {
        const UISubsystem* const pUI = findUISystem();
        return pUI != nullptr && pUI->isInitialized();
    }

    bool UIPreviewViewModel::syncPreview( string_view documentPath )
    {
        if ( documentPath.empty() )
            return false; // 문서 패널이 아직 읽지 않았다
        const UISubsystem* const pUI = findUISystem();
        if ( pUI == nullptr )
            return false; // 창이 `isUIRunning` 을 먼저 본다
        UIOffscreenScreensSubsystem& offscreen   = getOffscreenScreens();
        const UISubsystem&           ui          = *pUI;
        const UIResolutionPreset*    pResolution = loadSelectedResolution();
        if ( pResolution == nullptr )
        {
            _error = "UI preview resolutions could not be read (EditorDefaultAssets _uiResolutionPresets - see the log)";
            return false;
        }
        _viewport = _viewParams.makeViewport( ui.getScaleSettings(), *pResolution );
        UIPreviewLogic::makeTargetPath( _viewport, _nextTargetPath );
        const string& targetPath          = _nextTargetPath;
        const bool    bReopen             = _screen == kInvalidUIScreenHandle || offscreen.findScreen( _screen ) == nullptr || documentPath != string_view{ _openedDocument };
        const bool    bPreviousOpenFailed = bReopen && _error.empty() == false && documentPath == string_view{ _openedDocument };
        if ( bPreviousOpenFailed )
            return false; // 같은 문서가 지난번에 만들지 못했다 — 고칠 때까지(경로를 바꾸거나 다시 열기) 프레임마다 다시 시도하지 않는다
        if ( bReopen )
        {
            const string documentText{ documentPath };
            notifyTargetReleasing(); // 크기가 바뀌면 렌더 텍스처도 새것이다
            closePreview();          // 포인터 · 포커스를 놓고 화면을 닫는다(되돌리기 세대도 올린다)
            _screen             = offscreen.open( documentText, targetPath, _viewport );
            _openedDocument     = documentText;
            _targetPath         = targetPath;
            _error              = _screen == kInvalidUIScreenHandle ? SW_LOCKEY( "EditorUIPreview", "BuildFailed" ) : "";
            _bApplyLocalization = SW_TRUE;
        }
        else if ( _targetPath != targetPath )
        {
            // 해상도를 바꿔도 화면(트리, 고친 값)은 그대로 두고 그릴 렌더 텍스처만 새 크기의 것으로 옮긴다.
            notifyTargetReleasing();
            offscreen.setTargetPath( _screen, hashed_string( targetPath ) );
            _targetPath = targetPath;
        }
        if ( _screen != kInvalidUIScreenHandle )
            offscreen.setView( _screen, _viewport, _viewParams.getTextScale(), _viewParams.getTheme() );
        return bReopen && _screen != kInvalidUIScreenHandle;
    }

    void UIPreviewViewModel::syncTree( UIScreen& screen, bool bDirty )
    {
        // 문서를 다시 읽으면(저장, 에디터 밖 편집) 핫 리로드가 트리를 새로 지어 위젯 번호가 모두 바뀐다 — 고른 위젯은 문서 순서 번호로 이어 간다.
        WidgetTree&    tree   = screen.getTree();
        const Widget*  pRoot  = tree.getRoot();
        const WidgetID rootID = pRoot != nullptr ? pRoot->getID() : kInvalidWidgetID;
        if ( rootID == _seenRootID )
            return;
        const bool bRebuilt = _seenRootID != kInvalidWidgetID;
        _seenRootID         = rootID;
        _pointer.removeTree( tree );
        _focus.removeTree( tree );
        _pointerTracker.reset();
        if ( UIPreviewLogic::needsNewEditGeneration( bRebuilt, _bAwaitReload != SW_FALSE ) )
            ++_generation;
        _listBaseline.clear();
        _pendingPropertyEdit = nullopt; // 트리를 새로 지었다 — 끄던 구간은 끊는다(새 트리의 위젯이다)
        _baselineWidget      = kInvalidWidgetID;
        _selected            = _selectedOrdinal.has_value() ? UIPreviewLogic::findWidgetByOrdinal( tree, *_selectedOrdinal ) : kInvalidWidgetID;
        if ( bRebuilt )
        {
            // 다시 만든 트리는 디스크 문서 그대로다 — 고친 값과 입력 흉내의 흔적이 모두 사라졌다. 재생기도 새것이라 멈춤 표시를 남기지 않는다.
            if ( bDirty )
                SW_LOG_WARNING_ID( "UIPreview.UnsavedEditsDiscarded", "UI Preview: unsaved edits of '%#' are discarded because the file changed on disk", _openedDocument.c_str() );
            _bMutated = SW_FALSE;
            _animation.resetPlayback();
            setDirty( false );
            if ( _bAwaitReload )
            {
                _bAwaitReload       = SW_FALSE;
                _bReloadedAfterSave = true;
            }
        }
    }

    void UIPreviewViewModel::syncLanguage()
    {
        UIOffscreenScreensSubsystem& offscreen = getOffscreenScreens();
        LocalizationSubsystem*       pGame     = editor::EditorSubsystem::findSubsystem<LocalizationSubsystem>();
        if ( _listLanguage.empty() )
            UIPreviewLogic::makeLanguageChoices( pGame != nullptr ? pGame->getAvailableLanguages() : vector<string>{}, _listLanguage );
        if ( _language.empty() || pGame == nullptr )
        {
            if ( _pLocalization != nullptr )
            {
                offscreen.setLocalization( _screen, nullptr );
                _pLocalization.reset();
            }
            else if ( _bApplyLocalization && _screen != kInvalidUIScreenHandle )
            {
                offscreen.setLocalization( _screen, nullptr );
            }
            _bApplyLocalization = SW_FALSE;
            return;
        }

        // 문화권이 전역이라 게임 UI 의 언어는 건드리지 않는다 — 게임 관리자의 사본을 이 화면에만 적용한다. 게임 텍스트가 다시 읽히면(번역 핫 리로드) 사본도 다시 만든다.
        const uint32 gameRevision = pGame->getTextRevision();
        const bool   bNeedCopy    = _pLocalization == nullptr || gameRevision != _gameTextRevision;
        if ( bNeedCopy )
        {
            if ( _pLocalization == nullptr )
                _pLocalization = sw::make_unique<LocalizationSubsystem>();
            _pLocalization->copyStateFrom( *pGame );
            _gameTextRevision   = gameRevision;
            _bApplyLocalization = SW_TRUE;
        }
        if ( _pLocalization->getCurrentLanguage() != _language )
        {
            (void)_pLocalization->setCurrentLanguage( _language );
            _bApplyLocalization = SW_TRUE;
        }
        if ( _bApplyLocalization && _screen != kInvalidUIScreenHandle )
        {
            offscreen.setLocalization( _screen, _pLocalization.get() );
            _bApplyLocalization = SW_FALSE;
        }
    }

    void UIPreviewViewModel::selectLanguage( uint32 index )
    {
        if ( index >= _listLanguage.size() )
            return;
        _language      = _listLanguage[index];
        _languageIndex = index;
    }

    UIScreen* UIPreviewViewModel::findPreviewScreen() const
    {
        UIOffscreenScreensSubsystem* pOffscreen = editor::EditorSubsystem::findSubsystem<UIOffscreenScreensSubsystem>();
        return pOffscreen != nullptr ? pOffscreen->findScreen( _screen ) : nullptr;
    }

    bool UIPreviewViewModel::canSaveDocument() const
    {
        return _bMutated == false && _screen != kInvalidUIScreenHandle && _openedDocument.empty() == false;
    }

    bool UIPreviewViewModel::saveDocument( AssetWriter& writer )
    {
        UIDocumentCacheSubsystem* pDocuments = editor::EditorSubsystem::findSubsystem<UIDocumentCacheSubsystem>();
        const UIScreen*           pScreen    = findPreviewScreen();
        if ( pScreen == nullptr || pDocuments == nullptr )
            return false;
        const expected<string> text         = UIPreviewLogic::makeDocumentText( *pDocuments, *pScreen, _openedDocument, AssetFieldWrite::OmitDefaults );
        const expected<string> completeText = UIPreviewLogic::makeDocumentText( *pDocuments, *pScreen, _openedDocument, AssetFieldWrite::WriteAll );
        if ( text.has_value() == false || completeText.has_value() == false )
        {
            SW_LOG_ERROR_ID( "UIPreviewViewModel.UIPreviewCannotSaved", "UI Preview: '%#' cannot be saved - %#", _openedDocument.c_str(), ( text.has_value() ? completeText : text ).error() );
            return false;
        }
        const optional<DiskPath> path = editor::EditorSubsystem::getSubsystem<AssetPaths>().toDiskPath( _openedDocument );
        // 미리보기 사본은 기기 견본의 태그로 합친 변형이다 — 그 태그로 원본의 조건(`_when`)을 되돌려 쓴다(FileUtil 로 바로 쓰면 푼 변형이 파일에 박힌다).
        const AssetWriteResult saved = path.has_value() ? writer.save( *path, [&]( const AbsolutePath& writable )
        { return AssetSaveUtil::saveText( writable, AssetSaveUtil::SaveText::makeWithComplete( *text, *completeText ), &UIPreviewLogic::getAssetTagOverride( *pScreen ) ); } )
                                                        : AssetWriteResult::Failed;
        if ( saved == AssetWriteResult::Refused )
            return false; // 문이 이미 알렸다
        if ( saved == AssetWriteResult::Failed )
        {
            SW_LOG_ERROR_ID( "UIPreviewViewModel.UIPreviewCouldNot", "UI Preview: '%#' could not be written", _openedDocument.c_str() );
            return false;
        }
        SW_LOG_INFO_ID( "UIPreviewViewModel.UIPreviewSaved", "UI Preview: saved '%#'", _openedDocument.c_str() );
        _bAwaitReload       = SW_TRUE;
        _bReloadedAfterSave = false;
        return true;
    }

    void UIPreviewViewModel::select( WidgetID widget, uint32 ordinal )
    {
        _selected        = std::move( widget );
        _selectedOrdinal = ordinal;
    }

    void UIPreviewViewModel::selectAt( const WidgetTree& tree, const float2& point )
    {
        _selected        = UIPreviewLogic::findWidgetAt( tree, point );
        _selectedOrdinal = _selected != kInvalidWidgetID ? UIPreviewLogic::findWidgetOrdinal( tree, _selected ) : nullopt;
    }

    const vector<UIPreviewWidgetRow>& UIPreviewViewModel::updateWidgetRows( const WidgetTree& tree )
    {
        // 행은 위젯 번호 · 깊이 · 타입 · 이름이라 구조(붙기 · 떨어지기 · 이름)가 바뀔 때만 다시 짓는다.
        const bool bRowsStale = _pRowTree != &tree || _rowTreeGeneration != tree.getStructureGeneration();
        if ( bRowsStale )
        {
            UIPreviewLogic::collectWidgetRows( tree, _listRow );
            _pRowTree          = &tree;
            _rowTreeGeneration = tree.getStructureGeneration();
        }
        return _listRow;
    }

    void UIPreviewViewModel::captureBaseline( const Widget& widget )
    {
        finishPropertyInteraction(); // 쥔 구간은 지금 기준 값(그 위젯)의 것이다 — 기준을 바꾸기 전에 맺는다
        _listBaseline.clear();
        _baselineWidget       = widget.getID();
        const TypeInfo* pType = widget.getTypeInfo();
        if ( pType == nullptr )
            return;
        for ( const PropertyInfo& prop : pType->getProperties() )
        {
            if ( prop._container._category != ContainerCategory::None )
                continue; // 컨테이너는 텍스트 한 줄로 되돌릴 수 없다
            BaselineValue value{};
            value._name = prop._name.c_str();
            value._text = UIPreviewLogic::formatWidgetProperty( widget, prop );
            _listBaseline.push_back( std::move( value ) );
        }
    }

    void UIPreviewViewModel::syncBaseline( const Widget& widget )
    {
        if ( _baselineWidget != widget.getID() )
            captureBaseline( widget );
    }

    void UIPreviewViewModel::onPropertyEdited( const PropertyInfo& prop )
    {
        UIScreen* pScreen = findPreviewScreen();
        Widget*   pWidget = pScreen != nullptr ? pScreen->getTree().findWidgetByID( _selected ) : nullptr;
        if ( pWidget == nullptr || _selectedOrdinal.has_value() == false )
            return;
        pWidget->notifyPropertyWritten( prop ); // 인스펙터는 칸에 바로 쓴다 — 파생 상태 · 이름 표 · 무효화를 맞춘다
        setDirty( true );
        if ( prop._container._category != ContainerCategory::None )
        {
            captureBaseline( *pWidget ); // 컨테이너 편집은 되돌리기 항목을 남기지 못한다 — 그 뒤의 값을 기준으로 잡는다
            return;
        }
        const string name    = prop._name.c_str();
        const string newText = UIPreviewLogic::formatWidgetProperty( *pWidget, prop );
        // 끌어 바꾸는 값은 프레임마다 알려 온다 — 구간(위젯 활성 ~ 해제) 동안 쥐고 끝에 항목 하나로 남긴다. 기준 값은 구간이 끝날 때 옮긴다.
        const bool bSameSpan = _pendingPropertyEdit.has_value() && _pendingPropertyEdit->_name == name && _pendingPropertyEdit->_ordinal == *_selectedOrdinal &&
                               _pendingPropertyEdit->_generation == _generation;
        if ( bSameSpan == false )
            finishPropertyInteraction(); // 다른 프로퍼티의 구간이 열려 있었다 — 먼저 맺는다
        for ( const BaselineValue& baseline : _listBaseline )
        {
            if ( baseline._name != name )
                continue;
            if ( baseline._text == newText )
            {
                _pendingPropertyEdit = nullopt; // 구간 전 값으로 돌아왔다 — 남길 것이 없다
                return;
            }
            _pendingPropertyEdit = PendingPropertyEdit{ name, baseline._text, newText, *_selectedOrdinal, _generation };
            return;
        }
    }

    void UIPreviewViewModel::finishPropertyInteraction()
    {
        if ( _pendingPropertyEdit.has_value() == false )
            return;
        const PendingPropertyEdit edit = std::move( *_pendingPropertyEdit );
        _pendingPropertyEdit           = nullopt;
        pushPropertyEdit( edit );
        setBaselineText( edit._name, edit._newText );
    }

    void UIPreviewViewModel::setBaselineText( const string& propertyName, const string& text )
    {
        for ( BaselineValue& baseline : _listBaseline )
        {
            if ( baseline._name == propertyName )
                baseline._text = text;
        }
    }

    UIScreen* UIPreviewViewModel::findScreenOfGeneration( uint32 generation ) const
    {
        return generation == _generation ? findPreviewScreen() : nullptr;
    }

    const TypeInfo* UIPreviewViewModel::findWidgetType( const hashed_string& typeName )
    {
        const TypeRegistry* pRegistry = editor::EditorSubsystem::findSubsystem<TypeRegistry>();
        return pRegistry != nullptr ? pRegistry->findType( typeName ) : nullptr;
    }

    bool UIPreviewViewModel::commitSlotEdit( optional<uint32> ordinal, const string& oldText, const string& newText )
    {
        if ( ordinal.has_value() == false || newText == oldText )
            return false;
        pushPropertyEdit( PendingPropertyEdit{ Widget::getLayoutSlotPropertyName().get().c_str(), oldText, newText, *ordinal, _generation } );
        setDirty( true );
        _baselineWidget = kInvalidWidgetID; // 인스펙터의 기준 값을 다시 잡는다
        return true;
    }

    void UIPreviewViewModel::pushPropertyEdit( const PendingPropertyEdit& edit )
    {
        if ( PropertyName::fromData( hashed_string( edit._name.c_str() ) ) == Widget::getLayoutSlotPropertyName() )
            ++_slotEditCount;
        // 단계는 늘 적용한 것으로 답한다. 화면을 다시 지어 세대가 바뀌었으면 적용 함수가 아무것도 하지 않는데, 그 단계는 새 트리에 얹을 것이 없어 건너뛰는 것이 맞다.
        // 두 단계가 한 상태를 함께 쥔다(글 셋은 델리게이트 인라인 버퍼 40 B 에 들지 않는다).
        const shared_ptr<const PendingPropertyEdit> pStep = sw::make_shared<const PendingPropertyEdit>( edit );
        _pUndoRecorder->push( "Edit UI Widget", SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            (void)applyEditedText( pStep->_generation, pStep->_ordinal, pStep->_name, pStep->_oldText );
            return true;
        } ),
                              SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, pStep]()
        {
            (void)applyEditedText( pStep->_generation, pStep->_ordinal, pStep->_name, pStep->_newText );
            return true;
        } ),
                              static_cast<uint64>( edit._name.size() + edit._oldText.size() + edit._newText.size() ) );
    }

    void UIPreviewViewModel::afterStructureEdit( UIScreen& screen, optional<uint32> selectedOrdinal )
    {
        // 위젯이 붙거나 떨어졌다 — 호버 경로가 옛 위젯 번호를 보관하고 있을 수 있어 비우고, 고름과 기준 값을 새 구조에 맞춘다.
        WidgetTree& tree = screen.getTree();
        _pointer.clearHover();
        _pointerTracker.clearPointerInside();
        _baselineWidget  = kInvalidWidgetID;
        _selectedOrdinal = selectedOrdinal;
        _selected        = selectedOrdinal.has_value() ? UIPreviewLogic::findWidgetByOrdinal( tree, *selectedOrdinal ) : kInvalidWidgetID;
        setDirty( true );
    }

    void UIPreviewViewModel::refreshPalette()
    {
        TypeRegistry* pRegistry     = editor::EditorSubsystem::findSubsystem<TypeRegistry>();
        const uint32  generation    = TypeRegistry::getGeneration();
        const bool    bPaletteStale = _listPaletteType.empty() || generation != _paletteGeneration;
        if ( pRegistry != nullptr && bPaletteStale )
        {
            UIPreviewLogic::collectPaletteTypes( *pRegistry, _listPaletteType );
            _paletteGeneration = generation;
        }
    }

    bool UIPreviewViewModel::addWidget( UIScreen& screen, const hashed_string& typeName, Widget* pTarget )
    {
        const TypeInfo* pType = findWidgetType( typeName );
        WidgetTree&     tree  = screen.getTree();
        uint32          index{ 0 };
        PanelWidget*    pParent = UIPreviewLogic::findDropContainer( tree, pTarget, index );
        if ( pType == nullptr || pParent == nullptr )
            return false;
        const uint32 parentOrdinal = UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(); // 트리에서 찾은 패널이라 늘 있다
        Widget*      pAdded        = UIPreviewLogic::insertWidget( tree, *pType, parentOrdinal, index );
        if ( pAdded == nullptr )
        {
            SW_LOG_WARNING_ID( "UIPreviewViewModel.UIPreviewCannotAdded", "UI Preview: a '%#' cannot be added to '%#' (the panel takes no more children or the type cannot be built)", typeName.c_str(),
                               pParent->getName().c_str() );
            return false;
        }
        afterStructureEdit( screen, UIPreviewLogic::findWidgetOrdinal( tree, pAdded->getID() ) );
        const uint32 generation = _generation;
        _pUndoRecorder->push( "Add UI Widget", SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, parentOrdinal, index]()
        {
            (void)applyDetach( generation, parentOrdinal, index, shared_ptr<RemovedWidget>{} );
            return true;
        } ),
                              SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, typeName, parentOrdinal, index]()
        {
            (void)applyInsert( generation, typeName, parentOrdinal, index );
            return true;
        } ),
                              static_cast<uint64>( typeName.size() ) );
        return true;
    }

    bool UIPreviewViewModel::canAddWidget( WidgetTree& tree, const hashed_string& typeName, Widget* pTarget ) const
    {
        uint32 index{ 0 };
        return findWidgetType( typeName ) != nullptr && UIPreviewLogic::findDropContainer( tree, pTarget, index ) != nullptr;
    }

    bool UIPreviewViewModel::canDeleteSelected( const WidgetTree& tree ) const
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        return pWidget != nullptr && pWidget->getParent() != nullptr;
    }

    bool UIPreviewViewModel::deleteSelected( UIScreen& screen )
    {
        WidgetTree& tree    = screen.getTree();
        Widget*     pWidget = tree.findWidgetByID( _selected );
        if ( pWidget == nullptr || pWidget->getParent() == nullptr )
            return false; // 루트는 지우지 않는다(문서에는 루트가 있어야 한다)
        PanelWidget* pParent       = pWidget->getParent();
        const uint32 index         = pParent->findChildIndex( pWidget ).value();                          // 부모의 자식이라 늘 있다
        const uint32 parentOrdinal = UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(); // 트리 안 위젯의 부모라 늘 있다
        _pointer.clearHover();
        shared_ptr<RemovedWidget> pHolder = sw::make_shared<RemovedWidget>();
        pHolder->_pWidget                 = UIPreviewLogic::detachWidget( tree, parentOrdinal, index );
        if ( pHolder->_pWidget == nullptr )
            return false;
        afterStructureEdit( screen, parentOrdinal );
        const uint32 generation = _generation;
        const uint64 heldBytes  = UIPreviewLogic::measureWidgetBytes( *pHolder->_pWidget ); // 두 단계가 한 트리를 함께 쥔다
        _pUndoRecorder->push( "Delete UI Widget", SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, parentOrdinal, index, pHolder]()
        {
            (void)applyReattach( generation, parentOrdinal, index, pHolder );
            return true;
        } ),
                              SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, parentOrdinal, index, pHolder]()
        {
            (void)applyDetach( generation, parentOrdinal, index, pHolder );
            return true;
        } ),
                              heldBytes );
        return true;
    }

    void UIPreviewViewModel::reorderChild( uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex )
    {
        if ( applyMove( _generation, parentOrdinal, fromIndex, toIndex ) == false )
            return; // 옮기지 못했으면 되돌릴 것도 없다 — 항목을 남기면 Undo 가 빈 일을 하고 dirty 가 어긋난다
        ++_slotEditCount;
        const uint32 generation = _generation;
        _pUndoRecorder->push( "Reorder UI Widget", SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, parentOrdinal, fromIndex, toIndex]()
        {
            // 되돌리기라 from · to 를 일부러 바꿔 넘긴다.
            (void)applyMove( generation, parentOrdinal, toIndex, fromIndex );
            return true;
        } ),
                              SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, generation, parentOrdinal, fromIndex, toIndex]()
        {
            (void)applyMove( generation, parentOrdinal, fromIndex, toIndex );
            return true;
        } ),
                              0u );
    }

    bool UIPreviewViewModel::canMoveSelected( const WidgetTree& tree, int32 delta ) const
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        uint32        fromIndex{ 0 };
        uint32        toIndex{ 0 };
        return pWidget != nullptr && UIPreviewLogic::tryGetSiblingMove( *pWidget, delta, fromIndex, toIndex );
    }

    void UIPreviewViewModel::moveSelected( WidgetTree& tree, int32 delta )
    {
        const Widget* pWidget = tree.findWidgetByID( _selected );
        uint32        fromIndex{ 0 };
        uint32        toIndex{ 0 };
        if ( pWidget == nullptr || UIPreviewLogic::tryGetSiblingMove( *pWidget, delta, fromIndex, toIndex ) == false )
            return;
        reorderChild( UIPreviewLogic::findWidgetOrdinal( tree, pWidget->getParent()->getID() ).value(), fromIndex, toIndex ); // 트리 안 위젯의 부모라 늘 있다
    }

    void UIPreviewViewModel::dropLayoutHandle( WidgetTree& tree, Widget& widget, const float2& point )
    {
        PanelWidget* pParent = widget.getParent();
        if ( const BoxPanel* pBox = TypeCastUtil::castTo<const BoxPanel>( pParent ) )
        {
            // 상자: 분리해 다시 끼운다 — 구조 편집이라 부모 번호와 자식 번호로 되돌린다.
            uint32 fromIndex{ 0 };
            uint32 toIndex{ 0 };
            if ( UIPreviewLogic::tryGetBoxReorder( *pBox, widget, point, fromIndex, toIndex ) )
                reorderChild( UIPreviewLogic::findWidgetOrdinal( tree, pParent->getID() ).value(), fromIndex, toIndex ); // 트리 안 위젯의 부모라 늘 있다
            return;
        }
        const GridPanel*    pGrid     = TypeCastUtil::castTo<const GridPanel>( pParent );
        const PropertyInfo* pSlotProp = UIPreviewLogic::findWidgetProperty( widget, Widget::getLayoutSlotPropertyName().get() );
        if ( pGrid == nullptr || pSlotProp == nullptr )
            return;
        // 격자: 슬롯 편집이라 캔버스 손잡이와 같이 `_slot` 텍스트 전후를 남긴다.
        const string     oldText = UIPreviewLogic::formatWidgetProperty( widget, *pSlotProp );
        WidgetLayoutSlot slot    = widget.getLayoutSlot();
        if ( UIPreviewLogic::applyGridDrop( *pGrid, slot, point ) == false )
            return;
        widget.setLayoutSlot( slot );
        (void)commitSlotEdit( _selectedOrdinal, oldText, UIPreviewLogic::formatWidgetProperty( widget, *pSlotProp ) ); // 같으면 남기지 않는다
    }

    void UIPreviewViewModel::applyInsert( uint32 generation, const hashed_string& typeName, uint32 parentOrdinal, uint32 index )
    {
        UIScreen*       pScreen = findScreenOfGeneration( generation );
        const TypeInfo* pType   = findWidgetType( typeName );
        if ( pScreen == nullptr || pType == nullptr )
            return;
        Widget* pAdded = UIPreviewLogic::insertWidget( pScreen->getTree(), *pType, parentOrdinal, index );
        if ( pAdded != nullptr )
            afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( pScreen->getTree(), pAdded->getID() ) );
    }

    void UIPreviewViewModel::applyDetach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder )
    {
        UIScreen* pScreen = findScreenOfGeneration( generation );
        if ( pScreen == nullptr )
            return;
        _pointer.clearHover();
        unique_ptr<Widget> removed = UIPreviewLogic::detachWidget( pScreen->getTree(), parentOrdinal, index );
        if ( removed == nullptr )
            return;
        if ( pHolder != nullptr )
            pHolder->_pWidget = std::move( removed ); // 지우기를 다시 하면 되돌릴 때 끼울 위젯을 다시 맡는다
        afterStructureEdit( *pScreen, parentOrdinal );
    }

    void UIPreviewViewModel::applyReattach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder )
    {
        UIScreen*  pScreen             = findScreenOfGeneration( generation );
        const bool bCannotAttachWidget = pScreen == nullptr || pHolder == nullptr || pHolder->_pWidget == nullptr;
        if ( bCannotAttachWidget )
            return;
        Widget* pAttached = UIPreviewLogic::attachWidget( pScreen->getTree(), std::move( pHolder->_pWidget ), parentOrdinal, index );
        if ( pAttached != nullptr )
            afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( pScreen->getTree(), pAttached->getID() ) );
    }

    bool UIPreviewViewModel::applyMove( uint32 generation, uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex )
    {
        UIScreen* pScreen = findScreenOfGeneration( generation );
        if ( pScreen == nullptr || fromIndex == toIndex )
            return false;
        // 자식을 분리하고 끼워도 부모의 문서 순서 번호는 그대로다(부모가 자식보다 앞에 온다).
        WidgetTree& tree = pScreen->getTree();
        _pointer.clearHover();
        unique_ptr<Widget> moved = UIPreviewLogic::detachWidget( tree, parentOrdinal, fromIndex );
        if ( moved == nullptr )
            return false;
        Widget* pAttached = UIPreviewLogic::attachWidget( tree, std::move( moved ), parentOrdinal, toIndex );
        if ( pAttached == nullptr )
            return false;
        afterStructureEdit( *pScreen, UIPreviewLogic::findWidgetOrdinal( tree, pAttached->getID() ) );
        return true;
    }

    void UIPreviewViewModel::applyEditedText( uint32 generation, uint32 ordinal, const string& propertyName, const string& text )
    {
        UIScreen* pScreen = findScreenOfGeneration( generation ); // 그 뒤에 트리를 다시 지었으면 nullptr — 옛 항목이 새 트리에 값을 쓰지 않는다
        if ( pScreen == nullptr )
            return;
        Widget* pWidget = pScreen->getTree().findWidgetByID( UIPreviewLogic::findWidgetByOrdinal( pScreen->getTree(), ordinal ) );
        if ( pWidget == nullptr )
            return;
        const PropertyInfo* pProp = UIPreviewLogic::findWidgetProperty( *pWidget, hashed_string( propertyName.c_str() ) );
        if ( pProp == nullptr || UIPreviewLogic::applyWidgetProperty( *pWidget, *pProp, text ) == false )
        {
            SW_LOG_WARNING_ID( "UIPreviewViewModel.UIPreviewCouldNot2", "UI Preview: '%#' could not be restored to '%#'", propertyName.c_str(), text.c_str() );
            return;
        }
        setDirty( true );
        if ( _baselineWidget == pWidget->getID() )
            setBaselineText( propertyName, text );
    }

    void UIPreviewViewModel::setNavigationMode( bool bNavigation )
    {
        _bNavigationMode                        = bNavigation;
        UIOffscreenScreensSubsystem* pOffscreen = editor::EditorSubsystem::findSubsystem<UIOffscreenScreensSubsystem>();
        if ( pOffscreen != nullptr )
            pOffscreen->setNavigationMode( _screen, bNavigation );
    }

    void UIPreviewViewModel::setInteracting( bool bInteract )
    {
        _bInteract = bInteract;
        setNavigationMode( false );
        if ( bInteract == false )
        {
            _pointer.clearHover();
            _pointerTracker.reset();
        }
    }

    bool UIPreviewViewModel::navigateFocus( UIScreen& screen, uint32 direction )
    {
        setNavigationMode( true );
        WidgetTree& tree = screen.getTree();
        if ( _focus.findFocusedTree() == &tree && tree.getFocusedWidget() != kInvalidWidgetID )
            return _focus.navigate( tree, static_cast<UINavigationDirection>( direction ) );
        // 포커스가 아직 없으면 탐색 방식은 기본 포커스부터 시작한다(게임 화면이 열릴 때와 같다) — 첫 포커스 위젯을 잡는다.
        vector<Widget*> listWidget;
        tree.collectWidgetsInDocumentOrder( listWidget );
        for ( const Widget* pWidget : listWidget )
        {
            if ( pWidget->supportsFocus() && _focus.setFocus( tree, pWidget->getID() ) )
                return true;
        }
        return false;
    }

    void UIPreviewViewModel::acceptFocus( UIScreen& screen )
    {
        WidgetTree&   tree     = screen.getTree();
        const Widget* pFocused = tree.findWidgetByID( tree.getFocusedWidget() );
        if ( pFocused == nullptr )
            return;
        UIPointerEvent event{};
        event._position = pFocused->getGeometry().computeScreenBounds().getCenter();
        event._type     = UIPointerEventType::Move;
        (void)_pointer.process( tree, event );
        event._type = UIPointerEventType::Down;
        (void)_pointer.process( tree, event );
        event._type = UIPointerEventType::Up;
        (void)_pointer.process( tree, event );
        _pointerTracker.recordPosition( event._position );
        markPreviewMutated();
    }

    void UIPreviewViewModel::feedPointer( UIScreen& screen, const UIPreviewPointerInput& input )
    {
        const UIPreviewPointerTracker::Plan plan = _pointerTracker.step( input );
        if ( plan._bMoved && _bNavigationMode )
            setNavigationMode( false ); // 마우스를 움직이면 포인터 방식으로 돌아간다(포커스 테두리를 숨긴다)
        WidgetTree& tree = screen.getTree();
        for ( const UIPointerEvent& event : plan._listEvent )
        {
            const UIPointerResult result = _pointer.process( tree, event );
            if ( event._type == UIPointerEventType::Down && result._focusRequest != kInvalidWidgetID )
                (void)_focus.setFocus( tree, result._focusRequest );
        }
        if ( plan._bClearHover )
            _pointer.clearHover();
        if ( plan._bMutates )
            markPreviewMutated();
    }

    void UIPreviewViewModel::playAnimation( UIAnimationPlayer& player )
    {
        _animation.play( player );
        markPreviewMutated();
    }

    void UIPreviewViewModel::scrubAnimation( UIAnimationPlayer& player, float32 seconds )
    {
        _animation.scrub( player, seconds );
        markPreviewMutated();
    }

    void UIPreviewViewModel::updateWatchValues( const UIScreen* pScreen, bool bDirty, bool bTextureReady )
    {
        _watchValues = WatchValues{};
        if ( pScreen == nullptr )
            return;
        const WidgetTree& tree           = pScreen->getTree();
        _watchValues._bValid             = true;
        _watchValues._bDirty             = bDirty;
        _watchValues._bReloadedAfterSave = _bReloadedAfterSave;
        _watchValues._bTextureReady      = bTextureReady;
        _watchValues._languageIndex      = _languageIndex;
        const Widget* pRoot              = tree.getRoot();
        _watchValues._bRightToLeft       = pRoot != nullptr && pRoot->isRightToLeft();
        tree.collectWidgetsInDocumentOrder( _listWatchWidget ); // 멤버라 프레임마다 벡터를 새로 할당하지 않는다
        _watchValues._widgetCount = static_cast<uint32>( _listWatchWidget.size() );
        for ( const Widget* pWidget : _listWatchWidget )
        {
            const TextWidget* pText = TypeCastUtil::castTo<const TextWidget>( pWidget );
            if ( pText != nullptr )
            {
                _watchValues._firstTextBytes = static_cast<uint32>( pText->getDisplayText().size() );
                break;
            }
        }
        if ( _pointer.findHoverTree() == &tree )
        {
            const Widget* pHovered = tree.findWidgetByID( _pointer.getHoverPath().getLeaf() );
            if ( pHovered != nullptr )
            {
                const optional<uint32> hovered = UIPreviewLogic::findWidgetOrdinal( _listWatchWidget, pHovered->getID() );
                if ( hovered.has_value() )
                    _watchValues._hoveredOrdinal = static_cast<int32>( *hovered );
                _watchValues._bHoveredFocusable = pHovered->supportsFocus();
            }
        }
        if ( tree.getFocusedWidget() != kInvalidWidgetID )
        {
            const optional<uint32> focused = UIPreviewLogic::findWidgetOrdinal( _listWatchWidget, tree.getFocusedWidget() );
            if ( focused.has_value() )
                _watchValues._focusedOrdinal = static_cast<int32>( *focused );
        }
        const Widget* pSelected = tree.findWidgetByID( _selected );
        if ( pSelected != nullptr )
        {
            _watchValues._bSelectedValid     = true;
            _watchValues._selectedOpacity    = pSelected->getOpacity();
            _watchValues._bSlotEditable      = UIPreviewLogic::canEditSlotByHandle( *pSelected );
            _watchValues._selectedOffsetMinX = pSelected->getLayoutSlot()._offsetMin._x;
        }
        _watchValues._paletteCount  = static_cast<uint32>( _listPaletteType.size() );
        _watchValues._slotEditCount = _slotEditCount;
        float32 time{ 0.0f };
        float32 duration{ 0.0f };
        if ( _animation.tryGetPlaybackTime( pScreen->getAnimationPlayer(), time, duration ) )
        {
            _watchValues._animationTime     = time;
            _watchValues._bAnimationPlaying = _animation.isPaused() == false;
        }
    }

    RHITextureHandle UIPreviewViewModel::findTargetTexture() const
    {
        AssetManager* const    pAssets  = editor::EditorSubsystem::findSubsystem<AssetManager>();
        const Texture2D* const pTexture = pAssets != nullptr && _targetPath.empty() == false ? pAssets->getAssetCache<TextureCache>().find( _targetPath ) : nullptr;
        return pTexture != nullptr && pTexture->isRHIValid() ? pTexture->getHandle() : RHITextureHandle{ 0 };
    }

    UISubsystem* UIPreviewViewModel::findUISystem()
    {
        return editor::EditorSubsystem::findSubsystem<UISubsystem>();
    }

    void UIPreviewViewModel::collectThemeNames( vector<hashed_string>& outListName )
    {
        outListName.clear();
        for ( const UIThemeDef& theme : getThemeController().getCatalog()._listTheme )
        {
            outListName.push_back( theme._name );
        }
    }

    UIThemeSubsystem& UIPreviewViewModel::getThemeController()
    {
        return editor::EditorSubsystem::getSubsystem<UIThemeSubsystem>();
    }

    UIOffscreenScreensSubsystem& UIPreviewViewModel::getOffscreenScreens()
    {
        return editor::EditorSubsystem::getSubsystem<UIOffscreenScreensSubsystem>();
    }

    // ------------------------------------------------------------------------------
    // ViewParams
    // ------------------------------------------------------------------------------
    UIPreviewViewModel::ViewParams::ViewParams()
        : _resolutionTable{}
        , _theme{}
        , _resolutionIndex{ 0 }
        , _uiScale{ 1.0f }
        , _textScale{ 1.0f }
        , _safeZone{ 0.0f }
        , _bRotated{ SW_FALSE }
        , _bResolutionTableAttempted{ SW_FALSE }
    {
    }

    void UIPreviewViewModel::ViewParams::loadResolutionTable( const AssetID& tableID )
    {
        if ( _bResolutionTableAttempted == SW_TRUE )
            return;
        // 읽지 못하면(이유는 테이블이 알린다) 목록이 비어 미리보기를 세우지 않는다.
        _bResolutionTableAttempted = SW_TRUE;
        if ( _resolutionTable.loadFromAsset( tableID ) )
            _resolutionIndex = _resolutionTable.findDefaultIndex();
    }

    const UIResolutionPreset* UIPreviewViewModel::ViewParams::findResolution() const
    {
        if ( _resolutionIndex >= _resolutionTable._listResolution.size() )
            return nullptr; // 표를 읽지 못했다
        return &_resolutionTable._listResolution[_resolutionIndex];
    }

    UIViewport UIPreviewViewModel::ViewParams::makeViewport( const UIScaleSettings& scaleRule, const UIResolutionPreset& resolution ) const
    {
        // 돌리지 않은 견본은 표의 줄을 그대로 쓴다(이름 글이 든 줄을 프레임마다 복사하지 않는다).
        const UIResolutionPreset rotated = _bRotated == SW_TRUE ? UIPreviewLogic::rotatePreset( resolution ) : UIResolutionPreset{};
        return UIPreviewLogic::makeViewport( scaleRule, _bRotated == SW_TRUE ? rotated : resolution, _uiScale, _safeZone );
    }

    // ------------------------------------------------------------------------------
    // AnimationPlayback
    // ------------------------------------------------------------------------------
    UIPreviewViewModel::AnimationPlayback::AnimationPlayback()
        : _name{}
        , _scrubTime{}
        , _bLoop{ SW_FALSE }
        , _bPaused{ SW_FALSE }
    {
    }

    void UIPreviewViewModel::AnimationPlayback::resetPlayback()
    {
        _bPaused   = SW_FALSE;
        _scrubTime = Duration{};
    }

    const hashed_string& UIPreviewViewModel::AnimationPlayback::sync( const UIAnimationPlayer& player )
    {
        const vector<UIAnimation>& listAnimation = UIPreviewLogic::getAnimations( player );
        if ( listAnimation.empty() )
            return _name;
        if ( _name.empty() || player.findAnimation( _name ) == nullptr )
            _name = listAnimation[0]._name;
        return _name;
    }

    void UIPreviewViewModel::AnimationPlayback::choose( UIAnimationPlayer& player, const hashed_string& name )
    {
        player.stopAll();
        _name      = name;
        _bPaused   = SW_FALSE; // 앞 애니메이션의 멈춤 · 시각을 새 애니메이션으로 끌고 가지 않는다
        _scrubTime = Duration{};
    }

    void UIPreviewViewModel::AnimationPlayback::play( UIAnimationPlayer& player )
    {
        _bPaused = SW_FALSE;
        (void)player.play( _name, 1.0f, _bLoop == SW_TRUE ? 0u : 1u );
    }

    bool UIPreviewViewModel::AnimationPlayback::isActive( const UIAnimationPlayer& player ) const
    {
        float32 time{ 0.0f };
        float32 duration{ 0.0f };
        return player.tryGetPlaybackTime( _name, time, duration );
    }

    bool UIPreviewViewModel::AnimationPlayback::tryGetPlaybackTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration ) const
    {
        return player.tryGetPlaybackTime( _name, outTime, outDuration );
    }

    void UIPreviewViewModel::AnimationPlayback::togglePause( UIAnimationPlayer& player )
    {
        if ( isActive( player ) == false )
            return; // 떠 있지 않은 애니메이션에는 멈출 것이 없다 — 표시만 "Resume" 으로 바뀌었다
        _bPaused = _bPaused == false;
        player.setPaused( _name, _bPaused );
    }

    void UIPreviewViewModel::AnimationPlayback::stop( UIAnimationPlayer& player )
    {
        player.stop( _name );
        _bPaused = SW_FALSE;
    }

    bool UIPreviewViewModel::AnimationPlayback::readTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration )
    {
        outTime            = 0.0f;
        outDuration        = 0.0f;
        const bool bActive = player.tryGetPlaybackTime( _name, outTime, outDuration );
        if ( bActive )
        {
            _scrubTime = Duration::fromSeconds( outTime );
            return true;
        }
        const UIAnimation* pChosen = player.findAnimation( _name );
        outDuration                = pChosen != nullptr ? pChosen->computeDuration().toSecondsFloat32() : 0.0f;
        outTime                    = MathUtil::clamp( _scrubTime.toSecondsFloat32(), 0.0f, outDuration );
        return false;
    }

    void UIPreviewViewModel::AnimationPlayback::scrub( UIAnimationPlayer& player, float32 seconds )
    {
        _scrubTime = Duration::fromSeconds( seconds );
        _bPaused   = SW_TRUE;
        (void)player.seek( _name, seconds );
    }
} // namespace sw::editor
