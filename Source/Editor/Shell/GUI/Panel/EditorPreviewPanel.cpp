// 미리보기 창 바탕의 그리기(뷰포트 · 재생 막대)와 미리보기 씬 · 선택 · 창 스택입니다.
#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorPreviewPanel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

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
#include "Editor/Shell/Widget/Model/EditorTimelineState.h"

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
        /// @brief 뷰포트 최소 높이(96 DPI 픽셀) - 창이 낮아도 미리보기가 이 높이 아래로 줄지 않는다. 패널마다 160 · 200 · 220 으로 따로 두던 값을 하나로 합쳤다.
        constexpr EditorPx kMinViewportHeight{ 200.0f };

        /// @brief 뷰포트 옆 편집 칸의 폭(글자 수)입니다.
        constexpr float32 kEditorColumns = 48.0f;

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

    /**
     * @brief 재생/멈춤 · 한 프레임 · 속도 · 문지르기 · 맞춤 · 바닥 · 축, 둘째 줄에 하늘 · 모델입니다(언리얼 애셋 편집기 뷰포트 툴바 · Persona 재생 막대).
     * @details 그리기(`draw`, View)는 값만 고치고, 씬에 거는 일은 `apply`(Model)가 막대를 그린 뒤 같은 프레임에 한다 — 그 프레임의 씬 틱부터 따른다.
     *          재생과 속도는 미리보기 씬의 세계 시계(`SceneTimeClocks`) 배속으로 건다 — 애니메이션 · 파티클 · 물리가 한 번에 따른다.
     */
    class EditorPreviewPanel::PlaybackBar final
    {
    public:
        explicit PlaybackBar( EditorPreviewPanel& panel )
            : _panel{ panel }
            , _scrubTimeline{}
            , _requestedSky{}
            , _requestedModel{}
            , _speedIndex{ kDefaultSpeedIndex }
            , _stepFramesLeft{ 0 }
            , _bPaused{ SW_FALSE }
            , _bFloorShown{ SW_TRUE }
            , _bAxesShown{ SW_TRUE }
            , _bFloorChanged{ SW_FALSE }
        {
        }

        /** @brief 뷰포트 왼쪽 위 모서리 @p origin 안쪽에 막대를 그립니다. 씬이 없거나 뷰포트 크기 @p size 가 너무 작으면 그리지 않습니다. */
        void draw( const float2& origin, const float2& size );
        /** @brief 막대가 고친 값을 미리보기 씬에 겁니다. 바뀐 바닥 보임, 고른 하늘 · 모델, 그리고 멈춤 · 속도 · 한 프레임 요청을 시간 배율에. */
        void apply();
        /** @brief 막대 상태(시간 배율 · 바닥 · 축 · 하늘 · 모델)를 감시 값이 읽는 자리에 남깁니다(가장 최근에 그린 창의 것). */
        void publish() const;
        /** @brief 새 씬의 바닥은 켜져 있다 — 막대에서 끈 채 다시 연 창은 다음 `apply` 가 다시 끈다. */
        void onSceneCreated() { _bFloorChanged = SW_TRUE; }

        bool isAxesShown() const { return _bAxesShown; }

    private:
        struct Speed
        {
            float32     _scale;
            const utf8* _pLabel;
        };

        /** @brief 하늘(기본 · `EditorToolDefaults::_listPreviewSky`)과 모델 고르기입니다. 고를 것이 없는 창에는 줄이 없습니다. @p scope 는 자동화 표식의 머리다. */
        void drawStageRow( string_view scope );
        /** @brief 하늘 프리팹 @p prefabPath 의 이름표입니다(`…/autumn_field_puresky.prefab.xml` → "Autumn Field Puresky"). 비면 기본 하늘이다. */
        static string makeSkyLabel( string_view prefabPath );

    private:
        static constexpr float32 kSpeedComboColumns  = 6.0f;
        static constexpr float32 kScrubSliderColumns = 16.0f;
        static constexpr float32 kSkyComboColumns    = 14.0f;
        static constexpr float32 kModelComboColumns  = 8.0f;
        static constexpr float32 kPausedTimeScale    = 0.0f; ///< 멈춘 미리보기 씬의 시간 배율
        static constexpr uint32  kDefaultSpeedIndex  = 3;
        /// @brief 재생 속도 칸 — 언리얼 Persona 재생 속도 메뉴 · 유니티 타임라인 배속과 같은 결의 고정 단계.
        static constexpr Speed kArrSpeed[] = {
            { 0.1f,  "0.1x"},
            {0.25f, "0.25x"},
            { 0.5f,  "0.5x"},
            { 1.0f,    "1x"},
            { 2.0f,    "2x"},
        };

        EditorPreviewPanel& _panel;
        EditorTimelineState _scrubTimeline;     ///< 문지르기 눈금자 상태(시퀀서와 같은 시간축 위젯 `EditorTimeline`)
        optional<string>    _requestedSky;      ///< 고른 하늘 프리팹(빈 글이면 기본 하늘) — `apply` 가 씬에 걸고 지운다
        string_view         _requestedModel;    ///< 고른 내장 도형(정적 글). 비면 바꾼 것이 없다
        uint32              _speedIndex;        ///< 재생 속도 칸(`kArrSpeed` 의 번호)
        uint32              _stepFramesLeft;    ///< 멈춘 채 한 프레임 나아가기 — 남은 프레임만큼 속도로 돈다
        uint8               _bPaused       : 1; ///< 멈춤
        uint8               _bFloorShown   : 1; ///< 바닥을 보인다
        uint8               _bAxesShown    : 1; ///< 축 방향 표시를 그린다
        uint8               _bFloorChanged : 1; ///< 바닥 보임을 씬에 걸어야 한다 — `apply` 가 걸고 지운다
    };

    /**
     * @brief 모듈을 내리면 엔진이 그 컴포넌트를 지운다(코드가 사라진다). 메인 씬은 게임 상태 봉투가 되돌리지만 미리보기 씬은 창의 것이라 여기서 맡는다.
     * @details 되돌리지 않으면 열린 프리팹의 다음 저장이 그 컴포넌트를 잃는다.
     */
    class EditorPreviewPanel::ModuleReloadState final
    {
    public:
        explicit ModuleReloadState( EditorPreviewPanel& panel )
            : _panel{ panel }
            , _listHeld{}
            , _unloadingSubscription{}
        {
        }

        /** @brief 모듈 내리기 알림(`ModulePhase::Unloading`)을 구독합니다. 미리보기 씬을 만들면 부릅니다. */
        void subscribe();
        /** @brief 구독을 풀고 맡은 상태를 버립니다. 미리보기 씬을 놓을 때 부릅니다. */
        void release();
        /** @brief 맡아 둔 상태를 같은 오브젝트(같은 id)에 되돌립니다. 새 이미지가 오른 뒤의 첫 그리기나 저장이 부른다. 맡은 것이 없으면 아무것도 하지 않습니다. */
        void restore();

    private:
        void onModuleUnloading( string_view moduleName );

    private:
        EditorPreviewPanel&                       _panel;
        vector<ScenePlaySnapshot::ObjectSnapshot> _listHeld;
        Subscription                              _unloadingSubscription;
    };

    class EditorPreviewPanel::WindowFocus final
    {
    public:
        explicit WindowFocus( EditorPreviewPanel& panel )
            : _panel{ panel }
            , _bApplied{ SW_FALSE }
        {
        }

        /** @brief @p bFocused 면 초점 씬과 창 선택을 이 창의 것으로 등록하고, 아니면 이 창이 등록해 둔 초점 씬을 해제합니다. Ctrl+Z 의 스택은 패널 관리자가 건다(`findPanelCommandStack`). */
        void apply( bool bFocused );

    private:
        EditorPreviewPanel& _panel;
        uint8               _bApplied : 1; ///< 이 창이 초점 씬을 등록해 두었다
    };

    void EditorPreviewPanel::beginPreviewFrame()
    {
        preparePreviewFrame( ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) );
    }

    float2 EditorPreviewPanel::computeViewportFillSize() const
    {
        const float32 minHeight  = kMinViewportHeight.toScreen();
        const ImVec2  available  = ImGui::GetContentRegionAvail();
        const bool    bScrollbar = ImGui::GetScrollMaxY() > 0.0f; // 이 창에 지금 세로 스크롤바가 있다 — 그 폭은 이미 빠졌다
        const float32 width      = available.x - ( bScrollbar ? 0.0f : ImGui::GetStyle().ScrollbarSize );
        return float2{ width > 1.0f ? width : 1.0f, available.y > minHeight ? available.y : minHeight };
    }

    EditorPreviewPanel::EditorSplit EditorPreviewPanel::drawPreviewViewportBesideEditor( bool bOrbitBlocked )
    {
        float2        viewSize    = computeViewportFillSize();
        const float32 editWidth   = EditorChrome::measureTextExtent( EditorTextExtent::ofText( kEditorColumns, 0.0f ) ).x;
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
        _pPlaybackBar->draw( float2{ origin.x, origin.y }, size );
        ImGui::SetCursorScreenPos( origin );
        _pPlaybackBar->apply();
        EditorPreviewViewportView::draw( _viewport, size, ( bFocused || bHovered ) && bOrbitBlocked == false );
        const bool bImageHovered = ImGui::IsItemHovered();
        if ( _pPlaybackBar->isAxesShown() )
            EditorPreviewViewportView::drawAxisIndicator( _viewport );
        if ( bImageHovered && EditorInputGUI::wasActionTriggered( EditorInputAction::ViewFrameHovered ) )
            framePreviewSubject();
        _pPlaybackBar->publish();
    }

    void EditorPreviewPanel::framePreviewSubject()
    {
        float3  center{};
        float32 radius{ 0.0f };
        if ( tryGetPreviewFrameSphere( center, radius ) )
            _viewport.frameSphere( center, radius );
    }

    string EditorPreviewPanel::PlaybackBar::makeSkyLabel( string_view prefabPath )
    {
        if ( prefabPath.empty() )
            return SW_LOCKEY( "EdCommon", "PreviewSkyDefault" );
        const string_view fileName = PathUtil::getFileNamePart( prefabPath );
        return EditorDisplayNameUtil::makeDisplayName( fileName.substr( 0, fileName.find( '.' ) ) );
    }

    void EditorPreviewPanel::PlaybackBar::draw( const float2& origin, const float2& size )
    {
        const EditorPreviewViewport& viewport  = _panel._viewport;
        const bool                   bTooSmall = size._x <= 1.0f || size._y <= 1.0f;
        if ( viewport.isInitialized() == false || bTooSmall )
            return;
        StringBuilder<constant::buffer::kMax128> scopeBuilder;
        scopeBuilder.appendFormat( "%#.preview", _panel.getDocumentType().getID() );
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
            if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, _bPaused ? EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPlay" ), "PreviewPlayPause" )
                                                                                    : EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewPause" ), "PreviewPlayPause" ) } ) )
                _bPaused = _bPaused == false;
            EditorAutomationTags::recordFormat( "%#.pause", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewPauseTip" ) );
            ImGui::SameLine();
            {
                const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( _bPaused == false );
                if ( EditorWidgets::drawButton( { EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewStep" ), "PreviewStep" ) } ) )
                    _stepFramesLeft = 1;
            }
            EditorAutomationTags::recordFormat( "%#.step", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewStepTip" ) );
            ImGui::SameLine();
            EditorChrome::setNextItemWidthColumns( kSpeedComboColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##previewSpeed", kArrSpeed[_speedIndex]._pLabel ) )
            {
                for ( uint32 index = 0; index < static_cast<uint32>( SW_COUNT_OF( kArrSpeed ) ); ++index )
                {
                    if ( EditorWidgets::drawSelectable( { kArrSpeed[index]._pLabel, index == _speedIndex } ) )
                        _speedIndex = index;
                }
            }
            EditorAutomationTags::recordFormat( "%#.speed", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewSpeedTip" ) );

            float32 time{ 0.0f };
            float32 duration{ 0.0f };
            if ( _panel.tryGetPreviewTimeline( time, duration ) && duration > 0.0f )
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
                EditorChrome::setNextItemWidthColumns( kScrubSliderColumns );
                ruler._width                      = EditorWidth::measured( labelWidth + ImGui::CalcItemWidth() ); // 막대 폭은 앞 슬라이더와 같은 16 칸
                const EditorTimelineResult result = ruler.drawRuler( _scrubTimeline );
                if ( result._bTimeChanged != SW_FALSE )
                {
                    _bPaused = SW_TRUE; // 문지르는 동안은 멈춘다(언리얼 Persona 타임라인과 같다)
                    _panel.seekPreviewTimeline( static_cast<float32>( result._time ) );
                }
            }

            float3     center{};
            float32    radius{ 0.0f };
            const bool bCanFrame = _panel.tryGetPreviewFrameSphere( center, radius );
            ImGui::SameLine();
            EditorWidgets::ButtonDesc frameButton = EditorWidgets::ButtonDesc::labeled( EditorButtonType::SmallText, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFrame" ), "PreviewFrame" ), SW_LOCKEY( "EdCommon", "PreviewFrameTip" ) );
            frameButton._pDisabledReason          = bCanFrame ? nullptr : "";
            frameButton._shortcut                 = EditorButtonShortcut::ofAction( EditorInputAction::ViewFrameHovered );
            if ( EditorWidgets::drawButton( frameButton ) )
                _panel.framePreviewSubject();
            EditorAutomationTags::recordFormat( "%#.frame", scope );
            if ( viewport.hasFloor() || _bFloorShown == false )
            {
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewFloor" ), "PreviewFloor" ), _bFloorShown != SW_FALSE } ) )
                {
                    _bFloorShown   = _bFloorShown == false;
                    _bFloorChanged = SW_TRUE; // 씬의 바닥 오브젝트는 Model(`apply`)이 켜고 끈다
                }
                EditorAutomationTags::recordFormat( "%#.floor", scope );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewFloorTip" ) );
            }
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Chip, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "PreviewAxes" ), "PreviewAxes" ), _bAxesShown != SW_FALSE } ) )
                _bAxesShown = _bAxesShown == false;
            EditorAutomationTags::recordFormat( "%#.axes", scope );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "PreviewAxesTip" ) );
            drawStageRow( scope );
        }
    }

    void EditorPreviewPanel::PlaybackBar::drawStageRow( string_view scope )
    {
        const bool        bSky   = _panel._viewport.hasSky();
        const string_view model  = _panel.getPreviewModel();
        const bool        bModel = model.empty() == false;
        if ( bSky )
        {
            const string& current = _panel._viewport.getSkyPrefab();
            EditorChrome::setNextItemWidthColumns( kSkyComboColumns );
            if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##previewSky", makeSkyLabel( current ).c_str() ) )
            {
                if ( EditorWidgets::drawSelectable( { makeSkyLabel( {} ).c_str(), current.empty() } ) )
                    _requestedSky = string{};
                EditorAutomationTags::recordFormat( "%#.sky.0", scope );
                uint32 skyIndex = 0;
                for ( const DataPath& sky : editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._listPreviewSky )
                {
                    ++skyIndex;
                    if ( EditorWidgets::drawSelectable( { makeSkyLabel( sky.get() ).c_str(), sky == current } ) )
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
        EditorChrome::setNextItemWidthColumns( kModelComboColumns );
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
        , _pSelection{ make_unique<EditorSelectionSubsystem>() }
        , _pPlaybackBar{ make_unique<PlaybackBar>( *this ) }
        , _pModuleReloadState{ make_unique<ModuleReloadState>( *this ) }
        , _pWindowFocus{ make_unique<WindowFocus>( *this ) }
    {
    }

    EditorPreviewPanel::~EditorPreviewPanel()
    {
        _pWindowFocus->apply( false );
        _pSelection->unlinkPreviewScope();
        _viewport.shutdown();
    }

    void EditorPreviewPanel::shutdown()
    {
        releasePreview();
    }

    void EditorPreviewPanel::releasePreview()
    {
        _pWindowFocus->apply( false );
        resetDocumentHistory(); // 창 스택의 명령은 이 씬의 키를 가리킨다 — 씬과 함께 버린다(되돌리기 어려운 결정 4)
        _pSelection->unlinkPreviewScope();
        _pModuleReloadState->release();
        _viewport.shutdown();
    }

    void EditorPreviewPanel::ModuleReloadState::subscribe()
    {
        _unloadingSubscription = editor::EditorSubsystem::getSubsystem<ModuleRegistrationHostSubsystem>().subscribeModulePhase(
            ModulePhase::Unloading, SW_DELEGATE_METHOD( ModuleRegistrationHostSubsystem::ModulePhaseDelegate, &ModuleReloadState::onModuleUnloading, this ) );
    }

    void EditorPreviewPanel::ModuleReloadState::release()
    {
        _unloadingSubscription.reset();
        _listHeld.clear();
    }

    void EditorPreviewPanel::ModuleReloadState::onModuleUnloading( string_view moduleName )
    {
        Scene* const             pScene   = _panel._viewport.getScene();
        GameObjectManager* const pObjects = Scene::findObjectManager( pScene );
        if ( pObjects == nullptr )
            return;
        // 여러 모듈이 이어 내려가면(게임 + 키트) 오브젝트는 처음 걸린 때 한 번만 맡는다 — 그때는 컴포넌트가 다 있다.
        unordered_set<uint64> uniqueHeldID;
        for ( const ScenePlaySnapshot::ObjectSnapshot& held : _listHeld )
        {
            uniqueHeldID.insert( held._identity._objectID );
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
            _listHeld.push_back( std::move( entry ) );
        }
    }

    void EditorPreviewPanel::ModuleReloadState::restore()
    {
        if ( _listHeld.empty() )
            return;
        vector<ScenePlaySnapshot::ObjectSnapshot> listHeld;
        listHeld.swap( _listHeld ); // 되돌리다 실패해도 다음 그리기가 같은 상태를 다시 걸지 않는다
        Scene* const             pScene   = _panel._viewport.getScene();
        GameObjectManager* const pObjects = Scene::findObjectManager( pScene );
        if ( pObjects == nullptr )
            return;
        ObjectStateBatch batch( ObjectIDSpace::Live );
        for ( const ScenePlaySnapshot::ObjectSnapshot& held : listHeld )
        {
            GameObject* const pObject = pObjects->findGameObjectByID( held._identity._objectID );
            if ( pObject == nullptr )
                continue;
            ObjectLoadContext context{ SerializePurpose::Snapshot };
            context._pIdentity = &held._identity;
            context._pBatch    = &batch;
            if ( ObjectStateSerializer::load( pObject, held._bytes.data(), held._bytes.size(), context ) == 0 )
                SW_LOG_WARNING_ID( "EditorPreviewPanel.ModuleStateNotRestored", "%#: '%#' could not be restored after the module reload - reload the document", _panel.getPanelTitle(), pObject->getName().c_str() );
        }
        batch.finishLive();
        SW_LOG_INFO_ID( "EditorPreviewPanel.ModuleStateRestored", "%#: restored %# object(s) after the module reload", _panel.getPanelTitle(), static_cast<uint32>( listHeld.size() ) );
    }

    bool EditorPreviewPanel::prepareDocumentForSave()
    {
        _pModuleReloadState->restore();
        return EditorDocumentPanel::prepareDocumentForSave();
    }

    bool EditorPreviewPanel::prepareContentStep()
    {
        if ( EditorDocumentPanel::prepareContentStep() )
            return true;
        if ( _viewport.isInitialized() )
            return false;
        beginPreviewFrame();
        return _viewport.isInitialized(); // 만들지 못하면 본문이 뷰포트 없이 그린다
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
        _pModuleReloadState->subscribe();
        populatePreviewScene( *pScene );
        _pPlaybackBar->onSceneCreated();
        framePreviewSubject(); // 처음 카메라 = 맞춤(F) — 창마다 따로 두던 frameSphere 를 한 곳으로
    }

    void EditorPreviewPanel::PlaybackBar::publish() const
    {
        const EditorPreviewViewport&                     viewport = _panel._viewport;
        EditorPanelCollectionSubsystem::PreviewBarRecord record;
        record._timeScale    = _bPaused ? kPausedTimeScale : kArrSpeed[_speedIndex]._scale;
        record._bFloorShown  = _bFloorShown && viewport.hasFloor();
        record._bAxesShown   = _bAxesShown;
        record._bSkyPrefab   = viewport.hasSky() && viewport.getSkyPrefab().empty() == false;
        record._bModelSphere = _panel.getPreviewModel() == MeshAssetFormat::kBuiltinSphere;
        EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().setPreviewBarRecord( record );
    }

    void EditorPreviewPanel::preparePreviewFrame( bool bFocused )
    {
        ensurePreviewScene();
        _pModuleReloadState->restore();
        _pWindowFocus->apply( bFocused );
    }

    void EditorPreviewPanel::PlaybackBar::apply()
    {
        EditorPreviewViewport& viewport = _panel._viewport;
        if ( _bFloorChanged )
        {
            viewport.setFloorVisible( _bFloorShown );
            _bFloorChanged = SW_FALSE;
        }
        if ( _requestedSky.has_value() )
        {
            (void)viewport.setSkyPrefab( *_requestedSky ); // 실패하면 까닭은 로그에 있고 앞 하늘과 그 이름표가 남는다
            _requestedSky = nullopt;
        }
        if ( _requestedModel.empty() == false )
        {
            _panel.setPreviewModel( _requestedModel );
            _requestedModel = {};
        }
        Scene*                    pScene        = viewport.getScene();
        SceneSubsystem*           pSceneManager = EditorSubsystem::findSubsystem<SceneSubsystem>();
        const ScenePreviewPolicy* pPolicy       = pScene != nullptr && pSceneManager != nullptr ? pSceneManager->findPreviewPolicy( pScene ) : nullptr;
        if ( pPolicy == nullptr )
            return; // 붙인 씬(넷 재생)은 가진 쪽이 시간을 정한다
        const bool    bStep  = _bPaused && _stepFramesLeft > 0;
        const float32 wanted = _bPaused && bStep == false ? kPausedTimeScale : kArrSpeed[_speedIndex]._scale;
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

    void EditorPreviewPanel::WindowFocus::apply( bool bFocused )
    {
        Scene* pScene = _panel._viewport.getScene();
        if ( bFocused && pScene != nullptr )
        {
            if ( _bApplied )
                return;
            (void)editor::EditorSubsystem::getSubsystem<SceneSubsystem>().focusScene( pScene ); // 이 창의 씬이라 늘 알려진 씬이다
            if ( _panel._pSelection->isPreviewScope() )
                EditorFocusUtil::setFocusedSelection( _panel._pSelection.get() ); // 포커스를 잃어도 남는다 — 인스펙터가 이 선택을 고친다(`EditorFocusUtil::getFocusedSelection`)
            _bApplied = SW_TRUE;
            return;
        }
        if ( _bApplied == false )
            return;
        // 소멸자 · 종료에서도 오는 길이라 씬 관리자가 먼저 내려갔을 수 있다 — 초점 씬을 풀 대상이 없을 뿐 오류가 아니다.
        SceneSubsystem* pSceneManager    = EditorSubsystem::findSubsystem<SceneSubsystem>(); // 종료 순서에 따라 이미 없을 수 있다
        const bool      bOwnSceneFocused = pSceneManager != nullptr && pScene != nullptr && pSceneManager->getFocusedScene() == pScene;
        if ( bOwnSceneFocused )
            pSceneManager->clearSceneFocus();
        _bApplied = SW_FALSE;
    }
} // namespace sw::editor
