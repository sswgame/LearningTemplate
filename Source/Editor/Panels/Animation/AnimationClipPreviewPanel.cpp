/**
 * @file AnimationClipPreviewPanel.cpp
 * @brief 애니메이션 클립(`*.animclip`)을 고른 몸(프리팹)에 입혀 미리보기 씬에서 재생해 보고, 그 클립의 알림 · 커브 트랙을 고치는 창입니다(유니티 Animation 창 미리보기 · 모델 임포터의 Events, 언리얼 Animation Sequence 에디터에 해당합니다).
 * @details 몸 놓기 · 클립 재생 · 속도 · 반복 · 멈춤은 `AnimationClipPreviewViewModel`, 알림 · 커브 · 반복 덮어쓰기의 편집과 저장은 `ClipTrackEditModel`(둘 다 Model/, ImGui 없음)이 들고,
 *          이 창은 그리기와 미리보기 씬 · 뷰포트만 쥔다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Common/GUI/Panel/EditorPreviewPanel.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorTimeline.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"
#include "Editor/Panels/Animation/Model/AnimationClipPreviewViewModel.h"
#include "Editor/Panels/Animation/Model/ClipTrackEditModel.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class AnimationClipPreviewPanel
     * @brief 연 클립을 미리보기 씬의 몸 오브젝트(프리팹 루트의 `SkeletalAnimatorComponent`)로 재생하고, 길이 · 트랙 수 · 곡선 수를 보이며, 알림 · 커브 트랙을 고칩니다.
     * @details `.animclip` 은 애니메이션 임포트의 산출물이라 이 창이 쓰지 않는다. 저장이 쓰는 것은 클립이 나온 원본 모델의 곁 데이터(`<모델>.clips.json`)이고, 쓰고 나면 원본이 다시 임포트되어
     *          새 클립 파일(내용 키가 바뀐다)이 이 창의 문서가 된다(`ClipTrackEditModel`). 원본을 찾지 못한 클립은 보기만 한다.
     *          클립은 스켈레톤을 모르므로 입힐 몸(프리팹)을 사람이 고른다 — 몸의 루트에 `SkeletalAnimatorComponent` 가 있어야 하고, 클립의 트랙 이름이 그 스켈레톤의 뼈와 맞아야 움직인다
     *          (맞지 않으면 애니메이터가 오류를 남긴다). 트랙 편집은 몸 없이도 된다(재생 머리는 눈금자로 옮긴다).
     */
    class AnimationClipPreviewPanel : public EditorPreviewPanel
    {
    private:
        /// @brief 몸을 중심으로 화면에 담을 높이(미터)입니다 — 사람 크기 몸 하나가 들어간다.
        static constexpr float32 kFrameCenterHeight = 1.0f;
        /// @brief 화면에 담을 반지름(미터)입니다.
        static constexpr float32 kFrameRadius = 2.0f;
        /// @brief 트랙 이름 열 · 이름 칸 · 값 칸의 폭(글자 칸)입니다.
        static constexpr float32 kTrackLabelColumns = 14.0f;
        static constexpr float32 kNameFieldColumns  = 21.0f;
        static constexpr float32 kValueFieldColumns = 16.0f;
        /// @brief 시각 · 길이 값 칸의 끌기 걸음(초)과 곡선 값 칸의 끌기 걸음입니다.
        static constexpr float32 kTimeDragStep  = 0.01f;
        static constexpr float32 kValueDragStep = 0.01f;
        /// @brief 곡선 행의 높이(글자 줄)입니다 — 꺾은선이 보일 만큼.
        static constexpr float32 kCurveRowLines = 3.0f;
        /// @brief 시나리오 표식의 반 폭(96 DPI 기준 픽셀)입니다 — 시간축 위젯이 키 · 구간 가장자리를 잡는 반지름과 같다.
        static constexpr EditorPx kTrackMarkReach{ 4.0f };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "animation_clip_preview";

        AnimationClipPreviewPanel();

        const utf8* getPanelTitle() const override { return "Clip Preview"; }

        /** @brief 저장이 쓰는 파일은 연 클립이 아니라 원본 모델의 곁 데이터다. 고칠 수 없는 클립은 쓸 파일이 없다. */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override;
        /** @brief 문서 읽기는 곁 데이터를 읽지 않는다 — 기준은 `ClipTrackEditModel::openSource` 가 읽기 앞에 뜬다. */
        void collectFilesLoaded( vector<DiskPath>& /*outListPath*/ ) const override {}

        /** @brief 몸이 지금 재생하는 클립의 길이(초)입니다. 몸이 없거나 클립을 읽지 못했으면 false 입니다(감시 값 `Editor.ClipPreviewDuration`). */
        [[nodiscard]] bool findPreviewClipDuration( float32& outSeconds ) const;
        // 감시 값 읽기: 원본을 찾지 못해 고칠 수 없는 클립이면 false 입니다.
        /** @brief 곁 데이터를 고칠 수 있으면 1 입니다(감시 값 `Editor.ClipTrackEditable`). */
        bool isTrackEditable() const { return _tracks.isEditable(); }
        /** @brief 편집 중인 알림 수입니다(감시 값 `Editor.ClipNotifyCount`). */
        [[nodiscard]] bool tryGetNotifyCount( uint32& outCount ) const;
        /** @brief 고른 알림의 시각(초)입니다(감시 값 `Editor.ClipNotifyTime`). */
        [[nodiscard]] bool tryGetSelectedNotifyTime( float32& outSeconds ) const;
        /** @brief 고른 알림의 구간 길이(초)입니다(감시 값 `Editor.ClipNotifyDuration`). */
        [[nodiscard]] bool tryGetSelectedNotifyDuration( float32& outSeconds ) const;
        /** @brief 편집 중인 곡선 수입니다(감시 값 `Editor.ClipCurveCount`). */
        [[nodiscard]] bool tryGetCurveCount( uint32& outCount ) const;
        /** @brief 고른 곡선의 키 수입니다(감시 값 `Editor.ClipCurveKeyCount`). */
        [[nodiscard]] bool tryGetSelectedCurveKeyCount( uint32& outCount ) const;
        /** @brief 연 클립 파일(임포트 결과)에 구워진 알림 수입니다. 연 클립이 없으면 false 입니다(감시 값 `Editor.ClipImportedNotifyCount`). */
        [[nodiscard]] bool tryGetImportedNotifyCount( uint32& outCount ) const;

    protected:
        void               drawDocumentContent() override;
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override;
        /** @brief 읽기가 지지 않았고 원본의 곁 데이터를 열었을 때만 저장할 수 있습니다. */
        bool canSaveDocument() const override { return EditorPreviewPanel::canSaveDocument() && _tracks.isEditable(); }
        bool canAcceptDocumentPath( string_view assetPath ) const override;
        /**
         * @brief 곁 데이터의 저장 지점(편집 단계 번호)이 정본이다. 곁 데이터가 깨끗하면 스택 저장 지점을 지금 판으로 따라 찍는다.
         * @details 창 스택에는 저장이 쓰지 않는 미리보기 씬 편집(몸을 인스펙터로 고친 것)도 오른다 — 스택 판 번호로 보면 저장할 것이 없는데 미저장으로 남는다(`PairedAnimationPanel` 과 같다).
         */
        void syncDocumentDirty() override;

        /** @brief 미리보기 씬은 조명과 바닥뿐이다 — 몸은 "Spawn" 을 누르면 놓는다. */
        void populatePreviewScene( Scene& scene ) override;

        /** @brief 맞춤(F)과 창을 처음 열 때의 카메라가 담을 구입니다. */
        bool tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const override;

        /** @brief 문지르기 막대의 시각 · 길이 — 몸이 재생하는 클립입니다. */
        bool tryGetPreviewTimeline( float32& outTime, float32& outDuration ) const override;

        /** @brief 문지르기 막대가 고른 시각으로 몸의 클립을 옮깁니다. */
        void seekPreviewTimeline( float32 seconds ) override;

    private:
        struct TrackRows;

        ToolAssetLoadResult loadDocument( string_view path ) override;
        void                drawClipInfo();
        /** @brief 모델이 끄는 구간을 쥘지 읽는 함수입니다(생성자로 넘긴다). */
        EditInteraction readEditInteraction() const { return EditorWidgets::getEditInteraction(); }
        /** @brief 알림 · 커브 트랙(상태 줄 · 도구 줄 · 시간축 · 고른 것의 값 칸)을 그립니다. 고칠 수 없는 클립은 까닭 한 줄만 보인다. */
        void drawTracks();
        /** @brief 알림 더하기 · 빼기, 반복 덮어쓰기, 곡선 · 키 더하기 · 빼기 단추입니다. */
        void drawTrackToolbar();
        /** @brief 알림 @p selected 의 이름 · 시각 · 구간 길이 칸입니다. 없는 번호면 그리지 않습니다. */
        void drawSelectedNotify( int32 selected );
        /** @brief 곡선 @p selectedCurve 의 키 @p selectedKey 의 시각 · 값 칸입니다. 없는 번호면 그리지 않습니다. */
        void drawSelectedCurveKey( int32 selectedCurve, int32 selectedKey );
        /** @brief 트랙 편집 · 저장의 결과를 상태 줄에 반영합니다(거절한 까닭은 다음 성공한 편집이 지운다). */
        void reportTrackEdit( const expected<void>& result );

    private:
        AnimationClipPreviewViewModel _model;
        ClipTrackEditModel            _tracks;          ///< 알림 · 커브 · 반복 덮어쓰기(원본의 곁 데이터)
        EditorTimelineState           _trackTimeline;   ///< 트랙 시간축(`EditorTimeline`)의 키 끌기 · 입력 칸 상태. 고른 알림 · 키는 모델이 쥔다
        string                        _trackError;      ///< 마지막으로 거절된 편집 · 저장의 까닭
        string                        _newNotifyName;   ///< "Add Notify" 가 붙일 이름
        string                        _newCurveName;    ///< "Add Curve" 가 붙일 이름
        EditorTextFieldDraft          _notifyNameDraft; ///< 고른 알림의 이름 칸 초안(`EditorWidgets::drawCommittedText`)
        float32                       _trackTime;       ///< 트랙 시간축의 재생 머리(초). 몸이 재생 중이면 그 시각을 따른다
    };

    SW_EDITOR_PANEL( AnimationClipPreviewPanel, AnimationClipPreviewPanel::kPanelID, EditorPanelCategory::Tool, AnimationClipPreview );
    SW_AUTOMATION_PANEL_WATCH( editorClipPreviewDuration, "Editor.ClipPreviewDuration", "Seconds of the clip the Clip Preview panel body plays (fails while the panel is closed, has no body or the clip is not read)",
                               AnimationClipPreviewPanel, &AnimationClipPreviewPanel::findPreviewClipDuration, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipPreviewSceneFrames, "Editor.ClipPreviewSceneFrames", "Frames the Clip Preview panel asked the renderer to draw its preview scene",
                               AnimationClipPreviewPanel, &EditorPreviewPanel::getPreviewSceneFrameCount, Render );
    // 원본 찾기는 참조 색인(파일 감시 + 워커 읽기)을, 구워진 알림 수는 원본 임포트(워커)를 따른다 — 바깥 일이라 벽시계로 기다린다.
    // 활동 수 없음: 색인이 따라오는 것과 임포트가 끝나는 것은 사건 하나라 그 앞에 셀 진척이 없다(임포트의 진척은 `Editor.AssetImportBusy` 가 낸다).
    SW_AUTOMATION_WALL_WATCH( editorClipTrackEditable, "Editor.ClipTrackEditable", "1 when the Clip Preview panel found the source model of its clip and opened that clip's side data for editing",
                              (&EditorPanelWatch::readGetter<AnimationClipPreviewPanel, &AnimationClipPreviewPanel::isTrackEditable>), nullptr, Simulation );
    SW_AUTOMATION_WALL_WATCH( editorClipImportedNotifyCount, "Editor.ClipImportedNotifyCount",
                              "Notifies baked into the clip file the Clip Preview panel has open (the import result - follows a save once the source is imported again)",
                              (&EditorPanelWatch::readGetter<AnimationClipPreviewPanel, &AnimationClipPreviewPanel::tryGetImportedNotifyCount>), nullptr, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipNotifyCount, "Editor.ClipNotifyCount", "Notifies of the clip side data the Clip Preview panel edits (fails while the clip cannot be edited)", AnimationClipPreviewPanel,
                               &AnimationClipPreviewPanel::tryGetNotifyCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipNotifyTime, "Editor.ClipNotifyTime", "Clip time in seconds of the notify selected in the Clip Preview panel (fails while none is selected)", AnimationClipPreviewPanel,
                               &AnimationClipPreviewPanel::tryGetSelectedNotifyTime, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipNotifyDuration, "Editor.ClipNotifyDuration", "State length in seconds of the notify selected in the Clip Preview panel (0 for a one-shot notify)",
                               AnimationClipPreviewPanel, &AnimationClipPreviewPanel::tryGetSelectedNotifyDuration, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipCurveCount, "Editor.ClipCurveCount", "Curves of the clip side data the Clip Preview panel edits (fails while the clip cannot be edited)", AnimationClipPreviewPanel,
                               &AnimationClipPreviewPanel::tryGetCurveCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorClipCurveKeyCount, "Editor.ClipCurveKeyCount", "Keys of the curve selected in the Clip Preview panel (fails while none is selected)", AnimationClipPreviewPanel,
                               &AnimationClipPreviewPanel::tryGetSelectedCurveKeyCount, Simulation );

    /**
     * @brief 트랙 행입니다. 0 행은 알림(한 번 울리는 알림은 키, 구간 알림은 끌 수 있는 구간), 그 아래는 곡선마다 한 행(키 + 꺾은선)입니다.
     * @details 언리얼 Animation Sequence 에디터의 Notifies · Curves 트랙과 같은 꼴이다. 키 · 구간을 누르면 고르고, 끌어 놓으면 한 단계로 옮겨 간다.
     */
    struct AnimationClipPreviewPanel::TrackRows final : IEditorTimelineTrackSource
    {
        AnimationClipPreviewPanel& _panel;

        explicit TrackRows( AnimationClipPreviewPanel& panel )
            : _panel{ panel }
        {
        }

        int32   getRowCount() const override { return 1 + static_cast<int32>( _panel._tracks.getContent()._listCurve.size() ); }
        float32 getRowHeightLines( int32 row ) const override { return row == 0 ? 1.0f : kCurveRowLines; }

        void drawRowLabel( int32 row, float32 /*width*/ ) override
        {
            if ( row == 0 )
                ImGui::TextUnformatted( SW_LOCTEXT( "EdClipTrack", "NotifiesRow", "Notifies" ) );
            else
                ImGui::TextUnformatted( _panel._tracks.getContent()._listCurve[static_cast<size_t>( row - 1 )]._name.c_str() );
        }

        void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) override
        {
            const ClipTrackContent& content = _panel._tracks.getContent();
            if ( row > 0 )
            {
                const int32                          curveIndex  = row - 1;
                const vector<AnimationClipCurveKey>& listKey     = content._listCurve[static_cast<size_t>( curveIndex )]._listKey;
                const int32                          selectedKey = _panel._tracks.getSelectedCurve() == curveIndex ? _panel._tracks.getSelectedKey() : ClipTrackEditModel::kNoSelection;
                for ( size_t keyIndex = 0; keyIndex < listKey.size(); ++keyIndex )
                {
                    outListKey.emplace_back( static_cast<float64>( listKey[keyIndex]._time ), static_cast<int32>( keyIndex ) == selectedKey );
                }
                return;
            }
            const int32 selectedNotify = _panel._tracks.getSelectedNotify();
            for ( size_t notifyIndex = 0; notifyIndex < content._listNotify.size(); ++notifyIndex )
            {
                const AnimationNotifyEvent& notify    = content._listNotify[notifyIndex];
                const bool                  bSelected = static_cast<int32>( notifyIndex ) == selectedNotify;
                const float64               begin     = static_cast<float64>( notify._time );
                if ( notify._duration > Duration::zero() )
                    outListSection.emplace_back( begin, begin + notify._duration.toSeconds(), ImGui::GetColorU32( ImGuiCol_Header ), notify._name.c_str(), bSelected );
                else
                    outListKey.emplace_back( begin, bSelected );
            }
        }

        void drawRowGraph( int32 row, const EditorTimelineRowArea& area ) override
        {
            const ClipTrackContent& content = _panel._tracks.getContent();
            const float32           reach   = kTrackMarkReach.toScreen();
            if ( row == 0 )
            {
                for ( size_t notifyIndex = 0; notifyIndex < content._listNotify.size(); ++notifyIndex )
                {
                    const AnimationNotifyEvent& notify = content._listNotify[notifyIndex];
                    const float32               beginX = area.computeX( static_cast<float64>( notify._time ) );
                    if ( notify._duration > Duration::zero() )
                    {
                        // 끝 가장자리 표식은 구간 안쪽 잡는 폭이다 — 끝 시각 자체는 구간 밖이라 누르면 구간을 잡지 못한다.
                        const float32 endX = area.computeX( static_cast<float64>( notify._time ) + notify._duration.toSeconds() );
                        EditorAutomationTags::recordRectFormat( float2{ beginX + reach, area._top }, float2{ endX - reach, area._bottom }, "clip.notify.%#", notifyIndex );
                        EditorAutomationTags::recordRectFormat( float2{ endX - reach, area._top }, float2{ endX, area._bottom }, "clip.notifyEnd.%#", notifyIndex );
                    }
                    else
                    {
                        EditorAutomationTags::recordRectFormat( float2{ beginX - reach, area._top }, float2{ beginX + reach, area._bottom }, "clip.notify.%#", notifyIndex );
                    }
                }
                return;
            }
            // 곡선: 값의 범위를 행 높이에 맞춘 꺾은선(키 사이 선형 — 런타임 평가와 같다)과 키마다의 표식
            const size_t                         curveIndex = static_cast<size_t>( row - 1 );
            const vector<AnimationClipCurveKey>& listKey    = content._listCurve[curveIndex]._listKey;
            if ( listKey.empty() )
                return;
            float32 minValue = listKey[0]._value;
            float32 maxValue = listKey[0]._value;
            for ( const AnimationClipCurveKey& key : listKey )
            {
                minValue = MathUtil::min( minValue, key._value );
                maxValue = MathUtil::max( maxValue, key._value );
            }
            const float32 valueSpan = MathUtil::max( maxValue - minValue, MathUtil::kEpsilon );
            const float32 inset     = reach;
            const float32 height    = area._bottom - area._top - inset * 2.0f;
            const uint32  lineColor = ImGui::GetColorU32( ImGuiCol_PlotLines );
            ImDrawList*   pDrawList = ImGui::GetWindowDrawList();
            ImVec2        previous{};
            for ( size_t keyIndex = 0; keyIndex < listKey.size(); ++keyIndex )
            {
                const float32 x = area.computeX( static_cast<float64>( listKey[keyIndex]._time ) );
                const float32 y = area._bottom - inset - ( listKey[keyIndex]._value - minValue ) / valueSpan * height;
                if ( keyIndex > 0 )
                    pDrawList->AddLine( previous, ImVec2( x, y ), lineColor );
                previous = ImVec2( x, y );
                EditorAutomationTags::recordRectFormat( float2{ x - reach, area._top }, float2{ x + reach, area._bottom }, "clip.curve.%#.key.%#", curveIndex, keyIndex );
            }
        }

        void onRowPressed( int32 row, const EditorTimelinePress& press ) override
        {
            if ( row > 0 )
            {
                _panel._tracks.selectCurveKey( row - 1, press._keyIndex );
                return;
            }
            // 키도 구간도 아닌 곳을 누르면 고름을 풀고, 재생 머리를 옮기는 것은 위젯 결과(패널)가 한다.
            const bool bSection = press._keyIndex < 0 && press._sectionIndex >= 0;
            _panel._tracks.selectNotify( findNotifyIndex( bSection, bSection ? press._sectionIndex : press._keyIndex ) );
        }

        void onKeysMoved( float64 delta ) override
        {
            const ClipTrackContent& content    = _panel._tracks.getContent();
            const float32           clipLength = _panel._tracks.getClipLength().toSecondsFloat32();
            const int32             notify     = _panel._tracks.getSelectedNotify();
            if ( notify != ClipTrackEditModel::kNoSelection )
            {
                const uint32   notifyIndex = static_cast<uint32>( notify );
                const Duration duration    = content._listNotify[notifyIndex]._duration;
                const float32  time        = MathUtil::clamp( content._listNotify[notifyIndex]._time + static_cast<float32>( delta ), 0.0f, clipLength - duration.toSecondsFloat32() );
                _panel.reportTrackEdit( _panel._tracks.setNotifySpan( notifyIndex, time, duration ) );
                return;
            }
            const int32 curve = _panel._tracks.getSelectedCurve();
            const int32 key   = _panel._tracks.getSelectedKey();
            if ( curve == ClipTrackEditModel::kNoSelection || key == ClipTrackEditModel::kNoSelection )
                return;
            const AnimationClipCurveKey& moved = content._listCurve[static_cast<size_t>( curve )]._listKey[static_cast<size_t>( key )];
            const float32                time  = MathUtil::clamp( moved._time + static_cast<float32>( delta ), 0.0f, clipLength );
            _panel.reportTrackEdit( _panel._tracks.setCurveKey( static_cast<uint32>( curve ), static_cast<uint32>( key ), time, moved._value ) ); // 이웃 키를 넘는 끌기는 모델이 거절한다
        }

        bool allowsSectionDrag( int32 row ) const override { return row == 0; }

        void onSectionMoved( int32 /*row*/, int32 sectionIndex, EditorTimelineDragTarget target, float64 delta ) override
        {
            const int32 notify = findNotifyIndex( true, sectionIndex );
            if ( notify == ClipTrackEditModel::kNoSelection )
                return;
            const uint32                notifyIndex = static_cast<uint32>( notify );
            const AnimationNotifyEvent& event       = _panel._tracks.getContent()._listNotify[notifyIndex];
            const float32               clipLength  = _panel._tracks.getClipLength().toSecondsFloat32();
            const float32               length      = event._duration.toSecondsFloat32();
            const float32               shift       = static_cast<float32>( delta );
            float32                     time        = event._time;
            float32                     duration    = length;
            // 통째로 끌면 길이를 지키고, 가장자리를 끌면 맞은편은 제자리다(가장자리는 맞은편을 넘지 않는다).
            if ( target == EditorTimelineDragTarget::Section )
            {
                time = MathUtil::clamp( event._time + shift, 0.0f, clipLength - length );
            }
            else if ( target == EditorTimelineDragTarget::SectionEnd )
            {
                duration = MathUtil::clamp( length + shift, 0.0f, clipLength - event._time );
            }
            else
            {
                time     = MathUtil::clamp( event._time + shift, 0.0f, event._time + length );
                duration = event._time + length - time;
            }
            _panel.reportTrackEdit( _panel._tracks.setNotifySpan( notifyIndex, time, Duration::fromSeconds( duration ) ) );
        }

        void recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "clip.track.%#", row ); }

        const utf8* findRowEmptyHint( int32 row ) const override
        {
            return row == 0 ? SW_LOCTEXT( "EdClipTrack", "NoNotifiesHint", "No notifies - name one above and press Add Notify" )
                            : SW_LOCTEXT( "EdClipTrack", "NoKeysHint", "No keys - click this row to select the curve, then Add Key" );
        }

        /** @brief 알림 행의 @p ordinal 번째 구간(@p bSection) 또는 키(`collectRow` 순서)가 가리키는 알림 번호입니다. 없으면 `kNoSelection` 입니다. */
        int32 findNotifyIndex( bool bSection, int32 ordinal ) const
        {
            const vector<AnimationNotifyEvent>& listNotify = _panel._tracks.getContent()._listNotify;
            int32                               seen       = 0;
            for ( size_t notifyIndex = 0; notifyIndex < listNotify.size(); ++notifyIndex )
            {
                if ( ( listNotify[notifyIndex]._duration > Duration::zero() ) != bSection )
                    continue;
                if ( seen == ordinal )
                    return static_cast<int32>( notifyIndex );
                ++seen;
            }
            return ClipTrackEditModel::kNoSelection;
        }
    };

    AnimationClipPreviewPanel::AnimationClipPreviewPanel()
        : EditorPreviewPanel{ EditorAssetType{ AnimationClip::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        , _model{}
        , _tracks{ getDocumentCommandStack(), SW_DELEGATE_LAMBDA( ClipTrackEditModel::InteractionDelegate, [this]()
    { return readEditInteraction(); } ) } // 기반이 먼저 섰다. 편집이 이 창의 문서 스택에 올라 Ctrl+Z · History 창이 닿는다
        , _trackTimeline{}
        , _trackError{}
        , _newNotifyName{ "Notify" }
        , _newCurveName{ "Curve" }
        , _notifyNameDraft{}
        , _trackTime{ 0.0f }
    {
    }

    void AnimationClipPreviewPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        const AbsolutePath clipDataPath = _tracks.getClipDataPath();
        if ( clipDataPath.empty() == false )
            outListPath.push_back( clipDataPath );
    }

    void AnimationClipPreviewPanel::syncDocumentDirty()
    {
        if ( _tracks.isUnsaved() == false )
            clearDocumentDirty();
    }

    void AnimationClipPreviewPanel::drawDocumentContent()
    {
        _tracks.flushEdit(); // 지난 그리기에 놓은 끌기는 여기서 되돌리기 한 단계로 오른다
        updateFocusedDocument();
        ensureDocumentLoaded();
        beginPreviewFrame();
        drawDocumentOpenBar( "clip" );

        if ( getLoadedAssetPath().empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdLabel", "OpenAAnimclipClipPickABodyPrefab" ) );
            return;
        }

        ImGui::TextDisabled( "%s", getLoadedAssetPath().c_str() );
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "BodyPrefabSkeletalAnimatorOnItsRoot" ) );
        (void)EditorWidgets::drawTextField( "##clipPreview.body", _model.editBodyPrefabPath(), EditorWidth::fill() );
        EditorAutomationTags::record( "clip.bodyField" );
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "Spawn" ) } ) )
            _model.commitBodyPrefabPath();
        EditorAutomationTags::record( "clip.spawn" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "PlaceTheBodyInThePreviewScene" ) );

        if ( _model.hasBody( getPreviewScene() ) )
        {
            // 재생 · 멈춤 · 속도 · 문지르기는 뷰포트 위 공통 재생 막대가 맡는다(EditorPreviewPanel).
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "Restart" ) } ) )
                _model.requestReplay(); // 다음 그리기가 처음부터 다시 재생한다
            EditorAutomationTags::record( "clip.restart" );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Loop" ) ) );
            bool bLoop = _model.getLoopMode() == LoopMode::Loop;
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "Loop" ), &bLoop } ) )
                _model.setLoopMode( bLoop ? LoopMode::Loop : LoopMode::Once );
        }

        if ( isDocumentLoadFailed() == false ) // 읽지 못한 클립은 걸지 않는다
            _model.syncBody( getPreviewScene(), getLoadedAssetPath() );
        drawClipInfo();
        drawTracks();

        const float2 viewSize = computeViewportFillSize();
        drawPreviewViewport( viewSize, false ); // 기즈모가 없다
        EditorAutomationTags::record( "clip.previewScene" );
        EditorWidgets::drawPanelStatus( _model.getStatus().c_str() );
    }

    void AnimationClipPreviewPanel::drawClipInfo()
    {
        if ( _model.hasBody( getPreviewScene() ) == false )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoBodyYetEnterAPrefabPathAnd" ) );
            return;
        }
        AnimationClipPreviewInfo info;
        if ( _model.gatherClipInfo( getPreviewScene(), getLoadedAssetPath(), info ) == false )
            return; // 읽지 못했다 — 상태 줄이 알렸다
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "DurationSTracksCurves", TextArgumentList().addDecimal( "duration", info._duration.toSeconds(), 2 ).addInteger( "trackCount", static_cast<int64>( info._trackCount ) ).addInteger( "curvesCount", static_cast<int64>( info._curveCount ) ).addText( "loopingByDefault", info._defaultLoopMode == LoopMode::Loop ? "yes" : "no" ).addText( "rootMotionTrack", info._bHasRootMotion != SW_FALSE ? "yes" : "no" ).addText( "findNotifyTrack", info._bHasNotifyTrack != SW_FALSE ? "yes" : "no" ) ).c_str() );
    }

    void AnimationClipPreviewPanel::drawTracks()
    {
        _tracks.update( getAssetWriter() );
        // 저장 뒤 다시 임포트한 클립은 내용 키가 바뀐 새 파일이다 — 그 파일이 이 창의 문서가 된다.
        const optional<string> importedClip = _tracks.takeImportedClipPath();
        if ( importedClip.has_value() )
            requestOpenDocument( *importedClip );

        ImGui::Separator();
        ImGui::TextDisabled( "%s", _trackError.empty() ? _tracks.getStatus().c_str() : _trackError.c_str() );
        if ( _tracks.isEditable() == false )
            return;

        // 재생 머리 — 몸이 재생 중이면 그 시각, 몸이 없으면 눈금자로 고른 시각이다.
        float32 bodyTime     = 0.0f;
        float32 bodyDuration = 0.0f;
        if ( tryGetPreviewTimeline( bodyTime, bodyDuration ) )
            _trackTime = bodyTime;
        _trackTime = MathUtil::clamp( _trackTime, 0.0f, _tracks.getClipLength().toSecondsFloat32() );

        // 값 칸은 이 프레임이 시작할 때 고른 것을 그린다. 도구 줄 · 시간축에서 다른 알림을 누르면 고름은 바로 바뀌지만, 치던 칸은 이 프레임에 비활성이 되며 확정한다 —
        // 새로 고른 것으로 그리면 앞 알림의 칸에 친 글이 새 알림에 들어간다.
        const int32 shownNotify = _tracks.getSelectedNotify();
        const int32 shownCurve  = _tracks.getSelectedCurve();
        const int32 shownKey    = _tracks.getSelectedKey();
        drawTrackToolbar();

        EditorTimeline timeline;
        timeline._pID              = "##clipTracks";
        timeline._viewEnd          = _tracks.getClipLength().toSeconds();
        timeline._rangeEnd         = _tracks.getClipLength().toSeconds();
        timeline._time             = static_cast<float64>( _trackTime );
        timeline._labelWidth       = EditorWidth::columns( kTrackLabelColumns );
        timeline._pValueFormat     = "%.2f";
        timeline._pTimeLabelFormat = "%.2f s";
        timeline._pMark            = "clip.timeline";
        TrackRows                   trackRows{ *this };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _trackTimeline );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _trackTimeline, trackRows );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
        {
            _trackTime = static_cast<float32>( result._time );
            seekPreviewTimeline( _trackTime );
        }

        drawSelectedNotify( shownNotify );
        drawSelectedCurveKey( shownCurve, shownKey );
    }

    void AnimationClipPreviewPanel::drawTrackToolbar()
    {
        EditorChrome::setNextItemWidthColumns( kNameFieldColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##ClipNewNotify" ), _newNotifyName );
        EditorAutomationTags::record( "clip.notifyName" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( EditorButtonDesc::labeled( EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "AddNotify", "Add Notify" ),
                                                                   SW_LOCTEXT( "EdClipTrack", "AddNotifyTip", "Add a notify of this name at the playhead" ) ) ) )
            reportTrackEdit( _tracks.addNotify( hashed_string( _newNotifyName ), _trackTime ) );
        EditorAutomationTags::record( "clip.addNotify" );
        {
            const int32              selectedNotify = _tracks.getSelectedNotify();
            const ScopedEditorChrome disabledScope  = EditorChrome::beginDisabled( selectedNotify == ClipTrackEditModel::kNoSelection );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "RemoveNotify", "Remove Notify" ) } ) )
                reportTrackEdit( _tracks.removeNotify( static_cast<uint32>( selectedNotify ) ) );
        }
        EditorAutomationTags::record( "clip.removeNotify" );

        // 반복 덮어쓰기 — 적지 않으면 원본 클립의 기본을 따른다(쿠킹된 클립은 반복 여부 한 비트라 Once · Loop 둘뿐이다).
        const optional<LoopMode> loopMode      = _tracks.getContent()._loopMode;
        const utf8* const        pDefaultLabel = SW_LOCTEXT( "EdClipTrack", "LoopClipDefault", "Clip default" );
        const utf8* const        pOnceLabel    = SW_LOCTEXT( "EdClipTrack", "LoopOnce", "Once" );
        const utf8* const        pLoopLabel    = SW_LOCTEXT( "EdClipTrack", "LoopLoop", "Loop" );
        const bool               bOnce         = loopMode.has_value() && *loopMode == LoopMode::Once;
        const bool               bLoop         = loopMode.has_value() && *loopMode == LoopMode::Loop;
        const utf8*              pLoopPreview  = pDefaultLabel;
        if ( bOnce )
            pLoopPreview = pOnceLabel;
        else if ( bLoop )
            pLoopPreview = pLoopLabel;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "LoopOverride", "Loop override" ), SW_LOCTEXT( "EdClipTrack", "LoopOverrideTip", "Loop mode the import writes into the clip instead of the source default" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( const ScopedEditorMenu combo = EditorWidgets::beginCombo( "##ClipLoopOverride", pLoopPreview ) )
        {
            if ( EditorWidgets::drawSelectable( { pDefaultLabel, loopMode.has_value() == false } ) )
                reportTrackEdit( _tracks.setLoopMode( nullopt ) );
            if ( EditorWidgets::drawSelectable( { pOnceLabel, bOnce } ) )
                reportTrackEdit( _tracks.setLoopMode( LoopMode::Once ) );
            if ( EditorWidgets::drawSelectable( { pLoopLabel, bLoop } ) )
                reportTrackEdit( _tracks.setLoopMode( LoopMode::Loop ) );
        }
        EditorAutomationTags::record( "clip.loopOverride" );

        EditorChrome::setNextItemWidthColumns( kNameFieldColumns );
        EditorWidgets::inputText( SW_WIDGET_ID( "##ClipNewCurve" ), _newCurveName );
        EditorAutomationTags::record( "clip.curveName" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( EditorButtonDesc::labeled( EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "AddCurve", "Add Curve" ),
                                                                   SW_LOCTEXT( "EdClipTrack", "AddCurveTip", "Add an empty float curve of this name (the runtime reads it by name)" ) ) ) )
            reportTrackEdit( _tracks.addCurve( hashed_string( _newCurveName ) ) );
        EditorAutomationTags::record( "clip.addCurve" );
        // 단추마다 고름을 다시 읽는다 — 앞 단추가 곡선 · 키를 지웠으면 번호가 바뀌었다.
        {
            const int32              selectedCurve = _tracks.getSelectedCurve();
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( selectedCurve == ClipTrackEditModel::kNoSelection );
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "AddKey", "Add Key" ),
                                                                             SW_LOCTEXT( "EdClipTrack", "AddKeyTip", "Add a key to the selected curve at the playhead, with the value the curve has there" ) ) ) )
            {
                const float32 value = _tracks.getContent()._listCurve[static_cast<size_t>( selectedCurve )].evaluate( _trackTime );
                reportTrackEdit( _tracks.addCurveKey( static_cast<uint32>( selectedCurve ), _trackTime, value ) );
            }
        }
        EditorAutomationTags::record( "clip.addCurveKey" );
        {
            const int32              selectedKey   = _tracks.getSelectedKey();
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( selectedKey == ClipTrackEditModel::kNoSelection );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "RemoveKey", "Remove Key" ) } ) )
                reportTrackEdit( _tracks.removeCurveKey( static_cast<uint32>( _tracks.getSelectedCurve() ), static_cast<uint32>( selectedKey ) ) );
        }
        EditorAutomationTags::record( "clip.removeCurveKey" );
        {
            const int32              selectedCurve = _tracks.getSelectedCurve();
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( selectedCurve == ClipTrackEditModel::kNoSelection );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::Text, SW_LOCTEXT( "EdClipTrack", "RemoveCurve", "Remove Curve" ) } ) )
                reportTrackEdit( _tracks.removeCurve( static_cast<uint32>( selectedCurve ) ) );
        }
        EditorAutomationTags::record( "clip.removeCurve" );
    }

    void AnimationClipPreviewPanel::drawSelectedNotify( int32 selected )
    {
        if ( VectorUtil::isValidIndex( _tracks.getContent()._listNotify, selected ) == false )
            return;
        const ScopedEditorID       notifyID( selected ); // 알림마다 다른 칸이다 — ImGui 가 한 칸의 입력을 다음 알림으로 잇지 않는다
        const uint32               notifyIndex = static_cast<uint32>( selected );
        const AnimationNotifyEvent notify      = _tracks.getContent()._listNotify[notifyIndex]; // 값으로 든다 — 아래 편집이 목록을 바꾼다
        const float32              clipLength  = _tracks.getClipLength().toSecondsFloat32();
        const float32              length      = notify._duration.toSecondsFloat32();

        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "NotifyName", "Notify" ), SW_LOCTEXT( "EdClipTrack", "NotifyNameTip", "Name the notify table (.notifies.xml) maps to a handler" ) );
        string     committedName;
        const bool bNameCommitted = EditorWidgets::drawCommittedText( "##ClipNotifyName", _notifyNameDraft, notify._name.view(), committedName, EditorWidth::columns( kNameFieldColumns ) );
        EditorAutomationTags::record( "clip.selectedNotifyName" );
        if ( bNameCommitted )
            reportTrackEdit( _tracks.setNotifyName( notifyIndex, hashed_string( committedName ) ) );

        float32 time = notify._time;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "TimeSeconds", "Time (s)" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##ClipNotifyTime" ), &time, kTimeDragStep, 0.0f, clipLength - length, "%.3f" ) )
            reportTrackEdit( _tracks.setNotifySpan( notifyIndex, time, notify._duration ) );
        EditorAutomationTags::record( "clip.notifyTime" );
        ImGui::SameLine();
        float32 duration = length;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "DurationSeconds", "Duration (s)" ),
                                        SW_LOCTEXT( "EdClipTrack", "DurationTip", "Length of a state notify - 0 is a one-shot notify. Drag the end of its bar on the track to change it" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##ClipNotifyDuration" ), &duration, kTimeDragStep, 0.0f, clipLength - notify._time, "%.3f" ) )
            reportTrackEdit( _tracks.setNotifySpan( notifyIndex, notify._time, Duration::fromSeconds( duration ) ) );
        EditorAutomationTags::record( "clip.notifyDuration" );
    }

    void AnimationClipPreviewPanel::drawSelectedCurveKey( int32 selectedCurve, int32 selectedKey )
    {
        const vector<AnimationClipCurve>& listCurve = _tracks.getContent()._listCurve;
        if ( VectorUtil::isValidIndex( listCurve, selectedCurve ) == false )
            return;
        if ( VectorUtil::isValidIndex( listCurve[static_cast<size_t>( selectedCurve )]._listKey, selectedKey ) == false )
            return;
        const ScopedEditorID        curveID( selectedCurve ); // 키마다 다른 칸이다(`drawSelectedNotify` 와 같은 까닭)
        const ScopedEditorID        keyID( selectedKey );
        const uint32                curveIndex = static_cast<uint32>( selectedCurve );
        const uint32                keyIndex   = static_cast<uint32>( selectedKey );
        const AnimationClipCurveKey key        = _tracks.getContent()._listCurve[curveIndex]._listKey[keyIndex]; // 값으로 든다 — 아래 편집이 목록을 바꾼다

        float32 time = key._time;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "KeyTimeSeconds", "Key time (s)" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##ClipCurveKeyTime" ), &time, kTimeDragStep, 0.0f, _tracks.getClipLength().toSecondsFloat32(), "%.3f" ) )
            reportTrackEdit( _tracks.setCurveKey( curveIndex, keyIndex, time, key._value ) ); // 이웃 키를 넘는 시각은 모델이 거절한다
        EditorAutomationTags::record( "clip.curveKeyTime" );
        ImGui::SameLine();
        float32 value = key._value;
        EditorWidgets::drawInlineLabel( SW_LOCTEXT( "EdClipTrack", "KeyValue", "Value" ) );
        EditorChrome::setNextItemWidthColumns( kValueFieldColumns );
        if ( EditorWidgets::dragFloat( SW_WIDGET_ID( "##ClipCurveKeyValue" ), &value, kValueDragStep ) )
            reportTrackEdit( _tracks.setCurveKey( curveIndex, keyIndex, key._time, value ) );
        EditorAutomationTags::record( "clip.curveKeyValue" );
    }

    void AnimationClipPreviewPanel::reportTrackEdit( const expected<void>& result )
    {
        if ( result.has_value() )
        {
            _trackError.clear();
            return;
        }
        _trackError = toString( result.error() );
    }

    bool AnimationClipPreviewPanel::saveDocument( AssetWriter& writer )
    {
        const expected<void> saved = _tracks.save( writer );
        reportTrackEdit( saved );
        return saved.has_value();
    }

    bool AnimationClipPreviewPanel::findPreviewClipDuration( float32& outSeconds ) const
    {
        if ( _model.getClipLength() <= Duration::zero() || _model.hasBody( getPreviewScene() ) == false )
            return false;
        outSeconds = _model.getClipLength().toSecondsFloat32();
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetNotifyCount( uint32& outCount ) const
    {
        if ( _tracks.isEditable() == false )
            return false;
        outCount = static_cast<uint32>( _tracks.getContent()._listNotify.size() );
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetSelectedNotifyTime( float32& outSeconds ) const
    {
        const int32 selected = _tracks.getSelectedNotify();
        if ( selected == ClipTrackEditModel::kNoSelection )
            return false;
        outSeconds = _tracks.getContent()._listNotify[static_cast<size_t>( selected )]._time;
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetSelectedNotifyDuration( float32& outSeconds ) const
    {
        const int32 selected = _tracks.getSelectedNotify();
        if ( selected == ClipTrackEditModel::kNoSelection )
            return false;
        outSeconds = _tracks.getContent()._listNotify[static_cast<size_t>( selected )]._duration.toSecondsFloat32();
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetCurveCount( uint32& outCount ) const
    {
        if ( _tracks.isEditable() == false )
            return false;
        outCount = static_cast<uint32>( _tracks.getContent()._listCurve.size() );
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetSelectedCurveKeyCount( uint32& outCount ) const
    {
        const int32 selected = _tracks.getSelectedCurve();
        if ( selected == ClipTrackEditModel::kNoSelection )
            return false;
        outCount = static_cast<uint32>( _tracks.getContent()._listCurve[static_cast<size_t>( selected )]._listKey.size() );
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetImportedNotifyCount( uint32& outCount ) const
    {
        if ( getLoadedAssetPath().empty() || isDocumentLoadFailed() )
            return false;
        outCount = _tracks.getImportedNotifyCount();
        return true;
    }

    bool AnimationClipPreviewPanel::canAcceptDocumentPath( string_view assetPath ) const
    {
        return AssetRefBase::isPathOfTarget( assetPath, AnimationClip::kAssetType );
    }

    ToolAssetLoadResult AnimationClipPreviewPanel::loadDocument( string_view path )
    {
        const ToolAssetLoadResult result = loadModelDocument( _model, path );
        if ( result == ToolAssetLoadResult::Loaded )
        {
            // 트랙은 클립이 나온 원본의 곁 데이터다 — 원본을 찾지 못해도 클립은 보인다(고칠 수 없을 뿐이다).
            _tracks.openClip( getAssetWriter(), path );
            _trackError.clear();
            _notifyNameDraft.reset();
            _trackTime = 0.0f;
        }
        return result;
    }

    void AnimationClipPreviewPanel::populatePreviewScene( Scene& /*scene*/ )
    {
        _model.resetForNewScene();
    }

    bool AnimationClipPreviewPanel::tryGetPreviewFrameSphere( float3& outCenter, float32& outRadius ) const
    {
        outCenter = float3{ 0.0f, kFrameCenterHeight, 0.0f };
        outRadius = kFrameRadius;
        return true;
    }

    bool AnimationClipPreviewPanel::tryGetPreviewTimeline( float32& outTime, float32& outDuration ) const
    {
        if ( _model.tryGetPlayTime( getPreviewScene(), outTime ) == false )
            return false;
        outDuration = _model.getClipLength().toSecondsFloat32();
        return true;
    }

    void AnimationClipPreviewPanel::seekPreviewTimeline( float32 seconds )
    {
        _model.seek( getPreviewScene(), seconds );
    }
} // namespace sw::editor
