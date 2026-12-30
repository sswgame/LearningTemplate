// 미리보기 창 바탕의 그리기(뷰포트 · 재생 막대)와 미리보기 씬 · 선택 · 창 스택입니다.
#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/ObjectSnapshot.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPreviewViewportView.h"
#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorDisplayNameUtil.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/ScenePlaySnapshot.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/TypeInfo.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorPreviewPanelInternal
        {
            static constexpr float32 kSpeedComboColumns  = 6.0f;
            static constexpr float32 kScrubSliderColumns = 16.0f;

            struct PreviewSpeed
            {
                float32     _scale;
                const utf8* _pLabel;
            };
            /// @brief 재생 속도 칸 — 언리얼 Persona 재생 속도 메뉴 · 유니티 타임라인 배속과 같은 결의 고정 단계.
            static constexpr PreviewSpeed kArrPreviewSpeed[] = {
                { 0.1f,  "0.1x"},
                {0.25f, "0.25x"},
                { 0.5f,  "0.5x"},
                { 1.0f,    "1x"},
                { 2.0f,    "2x"},
            };
            /// @brief 뷰포트 최소 높이(96 DPI 픽셀) - 창이 낮아도 미리보기가 이 높이 아래로 줄지 않는다. 패널마다 160 · 200 · 220 으로 따로 두던 값을 하나로 합쳤다.
            static constexpr EditorPx kMinViewportHeight{ 200.0f };
            /// @brief 뷰포트 옆 편집 칸의 폭(글자 수)입니다.
            static constexpr float32 kEditorColumns = 48.0f;

            static constexpr uint32  kDefaultSpeedIndex = 3;
            static constexpr float32 kPausedTimeScale   = 0.0f; ///< 멈춘 미리보기 씬의 시간 배율

            static constexpr float32 kSkyComboColumns   = 14.0f;
            static constexpr float32 kModelComboColumns = 8.0f;

            /** @brief 하늘 프리팹 @p prefabPath 의 이름표입니다(`…/autumn_field_puresky.prefab.xml` → "Autumn Field Puresky"). 비면 기본 하늘이다. */
            static string makeSkyLabel( string_view prefabPath )
            {
                if ( prefabPath.empty() )
                    return SW_LOCKEY( "EdCommon", "PreviewSkyDefault" );
                const string_view fileName = PathUtil::getFileNamePart( prefabPath );
                return EditorDisplayNameUtil::makeDisplayName( fileName.substr( 0, fileName.find( '.' ) ) );
            }
        };

        /** @brief 가장 최근에 그린 미리보기 창의 재생 막대 칸 @p kField 입니다. */
        template <auto kField>
        [[nodiscard]] bool tryGetPreviewBar( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            outValue = static_cast<float64>( EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getPreviewBarRecord().*kField );
            return true;
        }

        /** @brief 감시 값 `Editor.PreviewTickCount` — 씬 매니저가 미리보기 씬들을 틱한 횟수의 합입니다. 숨은 창이면 늘지 않아야 한다. */
        [[nodiscard]] bool tryGetPreviewTickCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
            if ( pSceneManager == nullptr )
                return false;
            uint64 tickCount = 0;
            for ( const SceneSubsystem::PreviewEntry& entry : pSceneManager->getPreviewScenes() )
            {
                tickCount += entry._tickCount;
            }
            outValue = static_cast<float64>( tickCount );
            return true;
        }

        /** @brief 감시 값 `Editor.PreviewSceneCount` — 씬 매니저가 가진 미리보기 씬 수입니다. 미리보기 창을 닫으면 그 창의 씬이 빠진다(감사 E-14). */
        [[nodiscard]] bool tryGetPreviewSceneCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const SceneSubsystem* pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
            if ( pSceneManager == nullptr )
                return false;
            outValue = static_cast<float64>( pSceneManager->getPreviewScenes().size() );
            return true;
        }
    } // namespace

    void EditorPreviewPanel::beginPreviewFrame()
    {
        preparePreviewFrame( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) );
    }

    float2 EditorPreviewPanel::computeViewportFillSize() const
    {
        const float32 minHeight  = EditorPreviewPanelInternal::kMinViewportHeight.toScreen();
        const ImVec2  available  = ImGui::GetContentRegionAvail();
        const bool    bScrollbar = ImGui::GetScrollMaxY() > 0.0f; // 이 창에 지금 세로 스크롤바가 있다 — 그 폭은 이미 빠졌다
        const float32 width      = available.x - ( bScrollbar ? 0.0f : ImGui::GetStyle().ScrollbarSize );
        return float2{ width > 1.0f ? width : 1.0f, available.y > minHeight ? available.y : minHeight };
    }

    EditorPreviewPanel::EditorSplit EditorPreviewPanel::drawPreviewViewportBesideEditor( bool bOrbitBlocked )
    {
        float2        viewSize    = computeViewportFillSize();
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( EditorPreviewPanelInternal::kEditorColumns, 0.0f ) ).x;
        const bool    bSideBySide = viewSize._x > editWidth * 2.0f;
        if ( bSideBySide )
            viewSize._x -= editWidth + ImGui::GetStyle().ItemSpacing.x;
        else
            viewSize._y *= 0.5f;
        drawPreviewViewport( viewSize, bOrbitBlocked );
        return EditorSplit{ viewSize, bSideBySide ? SW_TRUE : SW_FALSE };
    }

    ScopedEditorChild EditorPreviewPanel::beginPreviewEditor( const EditorSplit& split, const utf8* pID )
    {
        if ( split._bSideBySide != SW_FALSE )
            ImGui::SameLine();
        return EditorWidgets::beginChild( pID, EditorSize{ EditorWidth::inherit(), EditorHeight::measured( split._viewSize._y ) }, ImGuiChildFlags_Borders );
    }

    void EditorPreviewPanel::drawPreviewViewport( const float2& size, bool bOrbitBlocked )
    {
        const bool   bFocused = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows );
        const bool   bHovered = ImGui::IsWindowHovered( ImGuiHoveredFlags_RootAndChildWindows );
        const ImVec2 origin   = ImGui::GetCursorScreenPos();
        // 막대는 이미지보다 먼저 연 자식 창이다 — 자식 창은 부모 내용 위에 그려지고 마우스도 먼저 받으며, 뒤에 놓는 이미지가 커서를 정상으로 되돌린다.
        drawPreviewBar( float2{ origin.x, origin.y }, size );
        ImGui::SetCursorScreenPos( origin );
        applyPreviewBar( EditorPreviewPanelInternal::kArrPreviewSpeed[_speedIndex]._scale );
        EditorPreviewViewportView::draw( _viewport, size, ( bFocused || bHovered ) && bOrbitBlocked == false );
        const bool bImageHovered = ImGui::IsItemHovered();
        if ( _bAxesShown )
            EditorPreviewViewportView::drawAxisIndicator( _viewport );
        if ( bImageHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::ViewFrameHovered ) )
            framePreviewSubject();
        publishPreviewBarState( EditorPreviewPanelInternal::kArrPreviewSpeed[_speedIndex]._scale );
    }

    void EditorPreviewPanel::framePreviewSubject()
    {
        float3  center{};
        float32 radius{ 0.0f };
        if ( tryGetPreviewFrameSphere( center, radius ) )
            _viewport.frameSphere( center, radius );
    }

    void EditorPreviewPanel::drawPreviewBar( const float2& origin, const float2& size )
    {
        const bool bTooSmall = size._x <= 1.0f || size._y <= 1.0f;
        if ( _viewport.isInitialized() == false || bTooSmall )
            return;
        StringBuilder<constant::buffer::kMax128> scopeBuilder;
        scopeBuilder.appendFormat( "%#.preview", getDocumentType().getID() );
        const string_view scope  = scopeBuilder.view();
        const float32     margin = ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetCursorScreenPos( ImVec2{ origin._x + margin, origin._y + margin } );
        const ScopedEditorStyle colors{
            { ImGuiCol_ChildBg, SW_THEME_COLOR( "Base", "PanelBg" ) }
        };
        const ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding;
        if ( const ScopedEditorChild childScope = EditorWidgets::beginChild( "##previewBar", EditorSize::inherit(), childFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings ) )
        {
            // 재생 · 멈춤 한 단추(라벨이 상태를 말한다) — 언리얼 Persona · 유니티 미리보기의 재생 단추.
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, _bPreviewPaused ? EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPlay" ), "PreviewPlayPause" )
                                                                                           : EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPause" ), "PreviewPlayPause" ) } ) )
                _bPreviewPaused = _bPreviewPaused == false;
            EditorAutomationTags::recordFormat( "%#.pause", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewPauseTip" ) );
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _bPreviewPaused == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewStep" ), "PreviewStep" ) } ) )
                    _stepFramesLeft = 1;
            }
            EditorAutomationTags::recordFormat( "%#.step", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewStepTip" ) );
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( EditorPreviewPanelInternal::kSpeedComboColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##previewSpeed", EditorPreviewPanelInternal::kArrPreviewSpeed[_speedIndex]._pLabel ) )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( EditorPreviewPanelInternal::kArrPreviewSpeed ) ); ++index )
                {
                    if ( EditorWidgets::drawSelectable( { EditorPreviewPanelInternal::kArrPreviewSpeed[index]._pLabel, index == _speedIndex } ) )
                        _speedIndex = index;
                }
            }
            EditorAutomationTags::recordFormat( "%#.speed", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewSpeedTip" ) );

            float32 time{ 0.0f };
            float32 duration{ 0.0f };
            if ( tryGetPreviewTimeline( time, duration ) && duration > 0.0f )
            {
                ImGui::SameLine();
                StringBuilder<constant::buffer::kMax128> scrubMark;
                scrubMark.appendFormat( "%#.scrub", scope );
                const float32  labelWidth = ImGui::CalcTextSize( "00.00 s" ).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                EditorTimeline ruler;
                ruler._pID              = "##previewScrub";
                ruler._viewEnd          = static_cast<float64>( duration );
                ruler._rangeEnd         = static_cast<float64>( duration );
                ruler._time             = static_cast<float64>( time );
                ruler._labelWidth       = EditorWidth::measured( labelWidth );
                ruler._pValueFormat     = "%.2f";
                ruler._pTimeLabelFormat = "%.2f s";
                ruler._pMark            = scrubMark.c_str();
                ruler._pTooltip         = SW_LOCKEY( "EdCommon", "PreviewScrubTip" );
                EditorChrome::setNextItemWidthColumns( EditorPreviewPanelInternal::kScrubSliderColumns );
                ruler._width                      = EditorWidth::measured( labelWidth + ImGui::CalcItemWidth() ); // 막대 폭은 앞 슬라이더와 같은 16 칸
                const EditorTimelineResult result = ruler.drawRuler( _scrubTimeline );
                if ( result._bTimeChanged != SW_FALSE )
                {
                    _bPreviewPaused = SW_TRUE; // 문지르는 동안은 멈춘다(언리얼 Persona 타임라인과 같다)
                    seekPreviewTimeline( static_cast<float32>( result._time ) );
                }
            }

            float3     center{};
            float32    radius{ 0.0f };
            const bool bCanFrame = tryGetPreviewFrameSphere( center, radius );
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bCanFrame == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFrame" ), "PreviewFrame" ) } ) )
                    framePreviewSubject();
            }
            EditorAutomationTags::recordFormat( "%#.frame", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewFrameTip" ) );
            if ( _viewport.hasFloor() || _bFloorShown == false )
            {
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFloor" ), "PreviewFloor" ), _bFloorShown != SW_FALSE } ) )
                {
                    _bFloorShown   = _bFloorShown == false;
                    _bFloorChanged = SW_TRUE; // 씬의 바닥 오브젝트는 Model(`applyPreviewBar`)이 켜고 끈다
                }
                EditorAutomationTags::recordFormat( "%#.floor", scope );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewFloorTip" ) );
            }
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewAxes" ), "PreviewAxes" ), _bAxesShown != SW_FALSE } ) )
                _bAxesShown = _bAxesShown == false;
            EditorAutomationTags::recordFormat( "%#.axes", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewAxesTip" ) );
            drawPreviewStageRow( scope );
            const ImVec2 barSize = ImGui::GetWindowSize();
            _previewBarSize      = float2{ barSize.x, barSize.y };
        }
    }

    void EditorPreviewPanel::drawPreviewStageRow( string_view scope )
    {
        using Internal           = EditorPreviewPanelInternal;
        const bool        bSky   = _viewport.hasSky();
        const string_view model  = getPreviewModel();
        const bool        bModel = model.empty() == false;
        if ( bSky )
        {
            const string& current = _viewport.getSkyPrefab();
            EditorChrome::setNextItemWidthColumns( Internal::kSkyComboColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##previewSky", Internal::makeSkyLabel( current ).c_str() ) )
            {
                if ( EditorWidgets::drawSelectable( { Internal::makeSkyLabel( {} ).c_str(), current.empty() } ) )
                    _requestedSky = string{};
                EditorAutomationTags::recordFormat( "%#.sky.0", scope );
                uint32 skyIndex = 0;
                for ( const DataPath& sky : editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._listPreviewSky )
                {
                    ++skyIndex;
                    if ( EditorWidgets::drawSelectable( { Internal::makeSkyLabel( sky.get() ).c_str(), sky == current } ) )
                        _requestedSky = sky.get();
                    EditorAutomationTags::recordFormat( "%#.sky.%#", scope, skyIndex );
                }
            }
            EditorAutomationTags::recordFormat( "%#.sky", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewSkyTip" ) );
        }
        if ( bModel == false )
            return;
        if ( bSky )
            ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( Internal::kModelComboColumns );
        // ImGui 는 널로 끝나는 글을 받는다 — `string_view` 는 그것을 보장하지 않으므로 스택 버퍼에 옮겨 넘긴다.
        StringBuilder<constant::buffer::kMax64> label;
        label.append( model );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##previewModel", label.c_str() ) )
        {
            for ( const string_view name : MeshAssetFormat::kArrBuiltinName )
            {
                label.clear();
                label.append( name );
                if ( EditorWidgets::drawSelectable( { label.c_str(), name == model } ) )
                    _requestedModel = name;
                EditorAutomationTags::recordFormat( "%#.model.%#", scope, name );
            }
        }
        EditorAutomationTags::recordFormat( "%#.model", scope );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewModelTip" ) );
    }

    // 미리보기 씬 · 창 선택 · 창 스택(ImGui 없음)
    SW_AUTOMATION_WATCH( editorPreviewTimeScale, "Editor.PreviewTimeScale", "Time scale the preview bar of the preview window drawn most recently gave its scene (0 while paused)",
                         &tryGetPreviewBar<&EditorPanelCollectionSubsystem::PreviewBarRecord::_timeScale>, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewFloorShown, "Editor.PreviewFloorShown", "1 when the preview window drawn most recently shows its floor", &tryGetPreviewBar<&EditorPanelCollectionSubsystem::PreviewBarRecord::_bFloorShown>, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewAxesShown, "Editor.PreviewAxesShown", "1 when the preview window drawn most recently draws its axis indicator", &tryGetPreviewBar<&EditorPanelCollectionSubsystem::PreviewBarRecord::_bAxesShown>, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewSkyIsPrefab, "Editor.PreviewSkyIsPrefab", "1 when the preview window drawn most recently shows a sky prefab (HDRI) instead of the default gradient",
                         &tryGetPreviewBar<&EditorPanelCollectionSubsystem::PreviewBarRecord::_bSkyPrefab>, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewModelIsSphere, "Editor.PreviewModelIsSphere", "1 when the preview window drawn most recently shows its subject on the default sphere",
                         &tryGetPreviewBar<&EditorPanelCollectionSubsystem::PreviewBarRecord::_bModelSphere>, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewSceneCount, "Editor.PreviewSceneCount", "Preview scenes the scene manager holds (a closed preview window holds none)", &tryGetPreviewSceneCount, Simulation );
    SW_AUTOMATION_WATCH( editorPreviewTickCount, "Editor.PreviewTickCount", "Ticks the scene manager gave all preview scenes (a hidden preview window adds none)",
                         &tryGetPreviewTickCount, Simulation );

    EditorPreviewPanel::EditorPreviewPanel( const EditorAssetType& type, EditorDocumentLoadPolicy loadPolicy, EditorTextExtent initialSize )
        : EditorDocumentPanel{ type, loadPolicy, initialSize }
        , _viewport{}
        , _scrubTimeline{}
        , _requestedSky{}
        , _requestedModel{}
        , _pSelection{ make_unique<EditorSelectionSubsystem>() }
        , _pModuleState{}
        , _moduleUnloadingSubscription{}
        , _bFocusApplied{ SW_FALSE }
        , _bPreviewPaused{ SW_FALSE }
        , _bFloorShown{ SW_TRUE }
        , _bAxesShown{ SW_TRUE }
        , _bFloorChanged{ SW_FALSE }
        , _previewBarSize{}
        , _speedIndex{ EditorPreviewPanelInternal::kDefaultSpeedIndex }
        , _stepFramesLeft{ 0 }
    {
    }

    EditorPreviewPanel::~EditorPreviewPanel()
    {
        applyWindowFocus( false );
        _pSelection->unlinkPreviewScope();
        _viewport.shutdown();
    }

    void EditorPreviewPanel::shutdown()
    {
        releasePreview();
    }

    void EditorPreviewPanel::releasePreview()
    {
        applyWindowFocus( false );
        resetDocumentHistory(); // 창 스택의 명령은 이 씬의 키를 가리킨다 — 씬과 함께 버린다(되돌리기 어려운 결정 4)
        _pSelection->unlinkPreviewScope();
        _moduleUnloadingSubscription.reset();
        _pModuleState.reset();
        _viewport.shutdown();
    }

    void EditorPreviewPanel::onModuleUnloading( string_view moduleName )
    {
        Scene* const             pScene   = _viewport.getScene();
        GameObjectManager* const pObjects = Scene::findObjectManager( pScene );
        if ( pObjects == nullptr )
            return;
        // 여러 모듈이 이어 내려가면(게임 + 키트) 오브젝트는 처음 걸린 때 한 번만 맡는다 — 그때는 컴포넌트가 다 있다.
        unordered_set<uint64> uniqueHeldID;
        if ( _pModuleState != nullptr )
        {
            for ( const ScenePlaySnapshot::ObjectSnapshot& held : _pModuleState->_listSnapshot )
            {
                uniqueHeldID.insert( held._identity._objectID );
            }
        }
        const hashed_string hashModule( moduleName.data(), static_cast<uint32>( moduleName.size() ) );
        vector<GameObject*> listObject;
        pObjects->getAllGameObjects( DevSceneIterationAccess::getKey(), listObject );
        for ( const GameObject* pObject : listObject )
        {
            const bool bLive = pObject != nullptr && pObject->isPendingDestroy() == false;
            if ( bLive == false || ContainerUtil::contains( uniqueHeldID, pObject->getObjectID() ) )
                continue;
            const bool bOwned = ContainerUtil::containsIf( pObject->getComponents(), [hashModule]( const Component* pComponent )
            { return pComponent != nullptr && pComponent->getTypeInfo() != nullptr && pComponent->getTypeInfo()->_moduleName == hashModule; } );
            if ( bOwned == false )
                continue;
            ScenePlaySnapshot::ObjectSnapshot entry;
            entry._identity = ObjectStateSerializer::captureIdentity( pObject );
            if ( ObjectStateSerializer::save( pObject, entry._bytes, ObjectSaveParams{ SerializePurpose::Snapshot } ) == false )
                continue; // 이유는 직렬화가 남겼다
            if ( _pModuleState == nullptr )
                _pModuleState = make_unique<ScenePlaySnapshot>();
            _pModuleState->_listSnapshot.push_back( std::move( entry ) );
        }
    }

    void EditorPreviewPanel::restoreModuleState()
    {
        if ( _pModuleState == nullptr )
            return;
        const unique_ptr<ScenePlaySnapshot> pState   = std::move( _pModuleState );
        Scene* const                        pScene   = _viewport.getScene();
        GameObjectManager* const            pObjects = Scene::findObjectManager( pScene );
        if ( pObjects == nullptr )
            return;
        ObjectStateBatch batch( ObjectIDSpace::Live );
        for ( const ScenePlaySnapshot::ObjectSnapshot& held : pState->_listSnapshot )
        {
            GameObject* const pObject = pObjects->findGameObjectByID( held._identity._objectID );
            if ( pObject == nullptr )
                continue;
            ObjectLoadContext context{ SerializePurpose::Snapshot };
            context._pIdentity = &held._identity;
            context._pBatch    = &batch;
            if ( ObjectStateSerializer::load( pObject, held._bytes.data(), held._bytes.size(), context ) == 0 )
                SW_LOG_WARNING_ID( "EditorPreviewPanel.ModuleStateNotRestored", "%#: '%#' could not be restored after the module reload - reload the document", getPanelTitle(), pObject->getName().c_str() );
        }
        batch.finishLive();
        SW_LOG_INFO_ID( "EditorPreviewPanel.ModuleStateRestored", "%#: restored %# object(s) after the module reload", getPanelTitle(), static_cast<uint32>( pState->_listSnapshot.size() ) );
    }

    bool EditorPreviewPanel::prepareDocumentForSave()
    {
        restoreModuleState();
        return EditorDocumentPanel::prepareDocumentForSave();
    }

    ScenePreviewPolicy EditorPreviewPanel::getPreviewPolicy() const
    {
        // 틱은 창이 이번 프레임에 그려질 때만이다(`ScenePreviewTick::WhenDrawn`) — 뒤 탭 · 접힌 창의 씬은 시간이 멈춘다.
        ScenePreviewPolicy policy;
        policy._tick     = ScenePreviewTick::WhenDrawn;
        policy._bPhysics = false;
        policy._bAudio   = false;
        policy._bPlay    = false;
        return policy;
    }

    void EditorPreviewPanel::ensurePreviewScene()
    {
        if ( _viewport.isInitialized() || _viewport.initialize( getPanelTitle(), getPreviewPolicy(), getPreviewEnvironment() ) == false )
            return;
        Scene* pScene = _viewport.getScene();
        if ( pScene == nullptr )
            return;
        _pSelection->linkPreviewScope( *pScene, getDocumentCommandStack() );
        _moduleUnloadingSubscription = editor::EditorSubsystem::getSubsystem<ModuleRegistrationHostSubsystem>().subscribeModulePhase(
            ModulePhase::Unloading, SW_DELEGATE_METHOD( ModuleRegistrationHostSubsystem::ModulePhaseDelegate, &EditorPreviewPanel::onModuleUnloading, this ) );
        populatePreviewScene( *pScene );
        _bFloorChanged = SW_TRUE; // 새 씬의 바닥은 켜져 있다 — 막대에서 끈 채 다시 연 창은 다시 끈다
        framePreviewSubject();    // 처음 카메라 = 맞춤(F) — 창마다 따로 두던 frameSphere 를 한 곳으로
    }

    void EditorPreviewPanel::publishPreviewBarState( float32 speed ) const
    {
        EditorPanelCollectionSubsystem::PreviewBarRecord record;
        record._timeScale    = _bPreviewPaused ? EditorPreviewPanelInternal::kPausedTimeScale : speed;
        record._bFloorShown  = _bFloorShown && _viewport.hasFloor();
        record._bAxesShown   = _bAxesShown;
        record._bSkyPrefab   = _viewport.hasSky() && _viewport.getSkyPrefab().empty() == false;
        record._bModelSphere = getPreviewModel() == MeshAssetFormat::kBuiltinSphere;
        EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().setPreviewBarRecord( record );
    }

    void EditorPreviewPanel::preparePreviewFrame( bool bFocused )
    {
        ensurePreviewScene();
        restoreModuleState();
        applyWindowFocus( bFocused );
    }

    void EditorPreviewPanel::applyPreviewBar( float32 speed )
    {
        if ( _bFloorChanged )
        {
            _viewport.setFloorVisible( _bFloorShown );
            _bFloorChanged = SW_FALSE;
        }
        if ( _requestedSky.has_value() )
        {
            (void)_viewport.setSkyPrefab( *_requestedSky ); // 실패하면 까닭은 로그에 있고 앞 하늘과 그 이름표가 남는다
            _requestedSky = nullopt;
        }
        if ( _requestedModel.empty() == false )
        {
            setPreviewModel( _requestedModel );
            _requestedModel = {};
        }
        Scene*                    pScene        = _viewport.getScene();
        SceneSubsystem*           pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        const ScenePreviewPolicy* pPolicy       = pScene != nullptr && pSceneManager != nullptr ? pSceneManager->findPreviewPolicy( pScene ) : nullptr;
        if ( pPolicy == nullptr )
            return; // 붙인 씬(넷 재생)은 가진 쪽이 시간을 정한다
        const bool    bStep  = _bPreviewPaused && _stepFramesLeft > 0;
        const float32 wanted = _bPreviewPaused && bStep == false ? EditorPreviewPanelInternal::kPausedTimeScale : speed;
        if ( bStep )
            --_stepFramesLeft;
        GameObjectManager* pObjects = Scene::findObjectManager( pScene );
        if ( pObjects != nullptr && pObjects->getTimeClocks().setScale( SceneTimeClocks::kWorldClock, wanted ) == false )
            SW_LOG_ERROR_ID( "EditorPreviewPanel.TimeScaleRefused", "미리보기 씬이 시간 배율 %# 을 거절했다", wanted );
    }

    bool EditorPreviewPanel::tryGetDocumentIsWatchAsset( float64& outValue ) const
    {
        const optional<string> wanted = EditorWatchUtil::findWatchedAssetPath();
        if ( wanted.has_value() == false )
            return false;
        outValue = wanted->empty() == false && hasDocument( *wanted ) ? 1.0 : 0.0;
        return true;
    }

    void EditorPreviewPanel::applyWindowFocus( bool bFocused )
    {
        Scene* pScene = _viewport.getScene();
        if ( bFocused && pScene != nullptr )
        {
            if ( _bFocusApplied )
                return;
            (void)editor::EditorSubsystem::getSubsystem<SceneSubsystem>().focusScene( pScene ); // 이 창의 씬이라 늘 알려진 씬이다
            if ( _pSelection->isPreviewScope() )
                EditorFocusUtil::setFocusedSelection( _pSelection.get() ); // 포커스를 잃어도 남는다 — 인스펙터가 이 선택을 고친다(`EditorFocusUtil::getFocusedSelection`)
            _bFocusApplied = SW_TRUE;
            return;
        }
        if ( _bFocusApplied == false )
            return;
        // 소멸자 · 종료에서도 오는 길이라 씬 관리자가 먼저 내려갔을 수 있다 — 초점 씬을 풀 대상이 없을 뿐 오류가 아니다.
        SceneSubsystem* pSceneManager    = EditorSubsystem::findSubsystem<SceneSubsystem>(); // 종료 순서에 따라 이미 없을 수 있다
        const bool      bOwnSceneFocused = pSceneManager != nullptr && pScene != nullptr && pSceneManager->getFocusedScene() == pScene;
        if ( bOwnSceneFocused )
            pSceneManager->clearSceneFocus();
        _bFocusApplied = SW_FALSE;
    }
} // namespace sw::editor
