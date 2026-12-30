/**
 * @file KartTrackPanel.cpp
 * @brief 카트 코스 편집 창입니다. 코스 목록(`*.karttracks.xml`)의 트랙을 골라 중심선 조절점을 평면 지도에서 끌고, 체크포인트 · 코인 · 아이템 상자 · 부스트 패드 · 노면 구간을 한 바퀴 시간축에 놓습니다.
 * @details 마리오 카트식 코스를 언리얼 스플라인 편집 · 유니티 Spline 패키지로 고치는 자리다. 지도의 중심선과 길이는 게임이 달리는 길(`KartTrack`)을 그대로 세운 것이다.
 *          문서 · 되돌리기 · 저장 · 검증은 틀(`CatalogDomainPanel`)이, 행과 편집 명령은 `KartTrackEditModel`(Model/, ImGui 없음)이 든다. 이 파일은 그리기와 누름 · 끌기 결과를 명령으로 넘기는 일만 한다.
 *          표지 놓기는 누를 때, 조절점 · 표지 · 구간 옮기기는 놓을 때 한 번 명령을 불러 한 번이 되돌리기 한 단계다.
 *          창이 열려 있는 동안 고른 트랙의 중심선 · 문 · 조절점을 씬 뷰에 겹쳐 그린다(시각화 `kartracing.track` — 보기 전용, 맵의 길과 코스가 맞는지 본다).
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Panels/Asset/Catalog/CatalogDomainPanel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorPlaneCanvas.h"
#include "Editor/Shell/Widget/EditorTimeline.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartTrackEditModel.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw
{
    // KartRacing 키트의 에디터 확장 글(에디터 현지화 폴더의 `plugins/kart_racing/`) — 이 모듈이 올라온 동안만 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다.
    SW_STATIC_REGISTRATION( LocalizationModuleProject, KartRacingKitEditor, "editor/localization/plugins/kart_racing/kart_racing.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    /**
     * @class KartTrackPanel
     * @brief 파일 머리말 참고.
     */
    class KartTrackPanel final : public CatalogDomainPanel
    {
    private:
        static constexpr EditorTextExtent kInitialSize    = EditorTextExtent::ofText( 150.0f, 46.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
        static constexpr float32          kListColumns    = 28.0f;                                     ///< 트랙 목록 폭(글자 칸 수)
        static constexpr float32          kLabelColumns   = 12.0f;                                     ///< 시간축의 표지 종류 열 폭(글자 칸 수)
        static constexpr float32          kMapLines       = 18.0f;                                     ///< 코스 지도 높이(줄 수)
        static constexpr float32          kMapPadRatio    = 0.5f;                                      ///< 지도 가장자리 여유(조절점 범위의 긴 변 비) — 조절점을 밖으로 끌어 낼 자리
        static constexpr float32          kMapMinExtent   = 10.0f;                                     ///< 조절점이 한 자리에 모여도 보이는 범위의 최소 폭(m)
        static constexpr float32          kCenterLineSize = 2.0f;                                      ///< 지도의 중심선 굵기
        static constexpr float32          kMarkerRadius   = 1.0f;                                      ///< 지도에 그리는 표지 원의 반지름(m)
        static constexpr float64          kLapSnap        = 0.005;                                     ///< 한 바퀴 시간축의 맞춤 걸음(비율 — 280 m 코스에서 1.4 m)
        static constexpr float32          kMinSurfaceSpan = 0.005f;                                    ///< 노면 구간의 가장 짧은 길이(비율)
        static constexpr float32          kNewSurfaceSpan = 0.05f;                                     ///< 노면 행의 빈 자리를 눌러 놓는 새 구간의 길이(비율 — 280 m 코스에서 14 m)
        static constexpr int32            kLapCellCount   = 10;                                        ///< 시나리오 표시가 한 바퀴를 나누는 칸 수(칸 하나가 0.1)
        static constexpr float32          kKeyMarkRatio   = 0.25f;                                     ///< 표지 표시의 반 폭(글자 줄 높이 비 — 키 마름모 크기쯤)
        static constexpr float32          kViewportLift   = 0.1f;                                      ///< 씬 뷰에 겹쳐 그리는 선을 바닥에서 띄우는 높이(m)
        static constexpr float32          kViewportPost   = 2.0f;                                      ///< 씬 뷰에 조절점을 세워 보이는 기둥 높이(m)
        /** @brief 표지 종류마다 시간축 한 행이고(행 번호 = 열거 값), 그 아래 한 행이 노면 구간입니다. */
        static constexpr int32 kSurfaceRow = static_cast<int32>( kEnumCount<KartMarkerType> );

        /** @brief 표지 행의 빈 자리를 누른 자리입니다(비율은 맞춘 값). */
        struct MarkerPress
        {
            KartMarkerType _type{ KartMarkerType::Checkpoint };
            float32        _at{ 0.0f };
        };

        /** @brief 노면 구간을 끌어 놓은 결과입니다. */
        struct SurfaceDrag
        {
            uint32                   _surface{ 0 };
            float32                  _deltaAt{ 0.0f };
            EditorTimelineDragTarget _target{ EditorTimelineDragTarget::Section };
        };

        /**
         * @brief 한 바퀴(비율 0..1) 시간축 행입니다 — 표지 종류마다 한 행(키)이고 마지막 행이 노면 구간이다. 누름 · 끌기는 적어 두고 시간축을 다 그린 뒤 창이 명령으로 넘긴다
         *        (그리는 중에 행을 다시 짓지 않는다).
         */
        struct LapTrack final : IEditorTimelineTrackSource
        {
            const KartTrackEditModel::Row& _track;
            optional<uint32>               _selectedMarker;
            optional<uint32>               _selectedSurface;
            vector<uint32>                 _listRowKeyMarker{}; ///< 지금 행의 키 → 표지 번호(`collectRow` 순서)
            optional<uint32>               _pressedMarker{};    ///< 누른 표지(고른다)
            optional<uint32>               _pressedSurface{};   ///< 누른 노면 구간(고른다)
            optional<MarkerPress>          _place{};            ///< 표지 행의 빈 자리를 눌렀다(놓는다)
            optional<float32>              _placeSurfaceAt{};   ///< 노면 행의 빈 자리를 눌렀다(그 비율에서 시작하는 구간을 놓는다)
            optional<SurfaceDrag>          _drag{};             ///< 노면 구간을 끌어 놓았다
            float32                        _keysDelta{ 0.0f };  ///< 고른 표지를 끌어 놓았다(0 이면 없다)

            LapTrack( const KartTrackEditModel::Row& track, const optional<uint32> selectedMarker, const optional<uint32> selectedSurface )
                : _track{ track }
                , _selectedMarker{ selectedMarker }
                , _selectedSurface{ selectedSurface }
            {
            }

            bool isSelected( uint32 marker ) const { return _selectedMarker.has_value() && *_selectedMarker == marker; }

            int32 getRowCount() const override { return kSurfaceRow + 1; }

            void drawRowLabel( int32 row, float32 /*width*/ ) override
            {
                // 이름표는 원소 이름(데이터 철자)이라 번역하지 않는다
                ImGui::TextUnformatted( row < kSurfaceRow ? EnumNameCache::getEnumName( static_cast<KartMarkerType>( row ) ) : "Surface" );
            }

            void collectRow( int32 row, vector<EditorTimelineKey>& outListKey, vector<EditorTimelineSection>& outListSection ) override
            {
                _listRowKeyMarker.clear();
                if ( row == kSurfaceRow )
                {
                    const uint32 color = ImGui::GetColorU32( ImGuiCol_Header );
                    for ( uint32 surface = 0; surface < static_cast<uint32>( _track._listSurface.size() ); ++surface )
                    {
                        const KartTrackEditModel::Row::SurfaceRow& item      = _track._listSurface[surface];
                        const bool                                 bSelected = _selectedSurface.has_value() && *_selectedSurface == surface;
                        outListSection.emplace_back( static_cast<float64>( item._from ), static_cast<float64>( item._to ), color, nullptr, bSelected );
                    }
                    return;
                }
                const KartMarkerType type = static_cast<KartMarkerType>( row );
                for ( uint32 marker = 0; marker < static_cast<uint32>( _track._listMarker.size() ); ++marker )
                {
                    const KartTrackEditModel::Row::MarkerRow& item = _track._listMarker[marker];
                    if ( item._type != type )
                        continue;
                    outListKey.emplace_back( static_cast<float64>( item._at ), isSelected( marker ) );
                    _listRowKeyMarker.push_back( marker );
                }
            }

            void drawRowGraph( int32 row, const IEditorTimelineTrackSource::RowArea& area ) override
            {
                // 시나리오가 한 바퀴의 칸을 눌러 표지를 놓고 표지 · 구간을 눌러 고르게 자리를 남긴다(자동화가 꺼져 있으면 글을 짓지 않는다).
                if ( EditorAutomationTags::isEnabled() == false )
                    return;
                const float64 cellSpan = 1.0 / static_cast<float64>( kLapCellCount );
                for ( int32 cell = 0; cell < kLapCellCount; ++cell )
                {
                    const float64 begin = static_cast<float64>( cell ) * cellSpan;
                    EditorAutomationTags::recordRectFormat( float2{ area.computeX( begin ), area._top }, float2{ area.computeX( begin + cellSpan ), area._bottom }, "kartTrack.cell.%#.%#", row, cell );
                }
                if ( row == kSurfaceRow )
                {
                    for ( uint32 surface = 0; surface < static_cast<uint32>( _track._listSurface.size() ); ++surface )
                    {
                        fixed_string<constant::buffer::kMax64> name;
                        formatstring( name, "kartTrack.surface.%#", surface );
                        area.recordSectionMarks( static_cast<float64>( _track._listSurface[surface]._from ), static_cast<float64>( _track._listSurface[surface]._to ), name.c_str() );
                    }
                    return;
                }
                const float32 halfMark = ImGui::GetTextLineHeight() * kKeyMarkRatio;
                for ( const uint32 marker : _listRowKeyMarker )
                {
                    const float32 x = area.computeX( static_cast<float64>( _track._listMarker[marker]._at ) );
                    EditorAutomationTags::recordRectFormat( float2{ x - halfMark, area._top }, float2{ x + halfMark, area._bottom }, "kartTrack.marker.%#", marker );
                }
            }

            void onRowPressed( int32 row, const IEditorTimelineTrackSource::Press& press ) override
            {
                if ( row == kSurfaceRow )
                {
                    // 구간을 누르면 고르고(위젯이 끌기도 시작한다) 빈 자리를 누르면 새 구간을 놓는다
                    const bool bSurface = 0 <= press._sectionIndex && static_cast<size_t>( press._sectionIndex ) < _track._listSurface.size();
                    if ( bSurface )
                        _pressedSurface = static_cast<uint32>( press._sectionIndex );
                    else
                        _placeSurfaceAt = static_cast<float32>( press._time );
                    return;
                }
                const bool bKey = 0 <= press._keyIndex && static_cast<size_t>( press._keyIndex ) < _listRowKeyMarker.size();
                if ( bKey )
                    _pressedMarker = _listRowKeyMarker[static_cast<size_t>( press._keyIndex )];
                else
                    _place = MarkerPress{ static_cast<KartMarkerType>( row ), static_cast<float32>( press._time ) };
            }

            void onKeysMoved( float64 delta ) override { _keysDelta = static_cast<float32>( delta ); }
            bool allowsSectionDrag( int32 row ) const override { return row == kSurfaceRow; }

            void onSectionMoved( int32 /*row*/, int32 sectionIndex, EditorTimelineDragTarget target, float64 delta ) override
            {
                const bool bSurface = 0 <= sectionIndex && static_cast<size_t>( sectionIndex ) < _track._listSurface.size();
                if ( bSurface == false )
                    return;
                _drag = SurfaceDrag{ static_cast<uint32>( sectionIndex ), static_cast<float32>( delta ), target };
            }

            void recordRowMark( int32 row ) const override { EditorAutomationTags::recordFormat( "kartTrack.row.%#", row ); }
        };

    public:
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "kart_track";

        KartTrackPanel();

        const utf8* getPanelTitle() const override { return "Kart Track Editor"; }

        /** @brief 연 파일의 트랙 수입니다(감시 값 `Editor.KartTrackCount`). */
        uint32 getTrackCount() const { return _model.getTrackCount(); }
        /** @brief 고른 트랙의 중심선 길이(m)입니다(감시 값 `Editor.KartTrackLength`). 고른 트랙이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetTrackLength( float32& outValue ) const;
        /** @brief 고른 트랙의 표지 수(체크포인트 · 코인 · 아이템 상자 · 부스트 패드)입니다(감시 값 `Editor.KartTrackMarkerCount`). 고른 트랙이 없으면 0 입니다. */
        uint32 getMarkerCount() const;
        /** @brief 고른 표지의 한 바퀴 비율입니다(감시 값 `Editor.KartTrackSelectedAt`). 고른 표지가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetSelectedAt( float32& outValue ) const;
        /** @brief 고른 조절점의 월드 X 입니다(감시 값 `Editor.KartTrackPointX`). 조절점이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetPointX( float32& outValue ) const;
        /** @brief 고른 트랙의 중심선 · 문 · 조절점을 씬 뷰 도형으로 @p outDrawList 에 더합니다(시각화 `kartracing.track`). 고른 트랙이 없거나 길이 서지 않았으면 아무것도 더하지 않는다. */
        void appendViewportShapes( EditorVisualizerDrawList& outDrawList ) const;
        /** @brief 고른 트랙을 씬 뷰에 겹쳐 그리는 선분 수입니다(감시 값 `Editor.KartTrackViewportLines` — 중심선 꺾은선 + 문 + 조절점 기둥). 그릴 것이 없으면 0 입니다. */
        uint32 getViewportLineCount() const;

    protected:
        CatalogDomainEditModel&       editDomainModel() override { return _model; }
        const CatalogDomainEditModel& getDomainModel() const override { return _model; }
        void                          onDomainDocumentLoaded() override;
        void                          drawCatalogList() override;
        void                          drawCatalogEditor() override;
        const utf8*                   getNoFileHint() const override { return SW_LOCKEY( "EdKartTrack", "NoFileHint" ); }

    private:
        /** @brief 고른 트랙입니다. 없으면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const KartTrackEditModel::Row* findSelectedTrack() const;
        /** @brief 고른 트랙의 고른 표지입니다. 없거나 사라졌으면 nullptr 입니다. */
        const KartTrackEditModel::Row::MarkerRow* findSelectedMarker() const;
        void                                      drawTrackMap( uint32 track );
        void                                      drawLapTimeline( uint32 track );
        /** @brief 시간축이 적어 둔 누름 · 끌기를 모델 명령으로 넘깁니다. */
        void applyLapInput( uint32 track, const LapTrack& lapTrack );
        /** @brief 고른 표지 · 노면 구간의 빼기 단추와 나머지 칸(옆 비킴 · 패드 크기 · 노면 성질 — 반사 칸 줄)입니다. */
        void drawMarkerBar( uint32 track );

    private:
        KartTrackEditModel       _model;
        EditorTimelineState      _timelineState;   ///< 한 바퀴 시간축의 끌기 · 입력 칸 상태
        EditorPlaneCanvas::State _mapState;        ///< 코스 지도의 끄는 손잡이
        optional<uint32>         _selectedMarker;  ///< 고른 표지(고른 트랙 안). 없으면 비어 있다
        optional<uint32>         _selectedSurface; ///< 고른 노면 구간(고른 트랙 안). 표지와 함께 고르지 않는다
        float64                  _previewAt;       ///< 시간축의 재생 머리(보기 상태)
        int32                    _selectedTrack;   ///< 고른 트랙 번호. 없으면 `constant::InvalidIndex::kInt32`
        uint32                   _selectedPoint;   ///< 고른 조절점 번호(고른 트랙 안)
    };

    namespace
    {
        struct KartTrackPanelInternal
        {
            /** @brief 시각화 툴바의 차례입니다(공원 배치 900 다음). */
            static constexpr int32 kVisualizerOrder = 910;

            /** @brief 열린 코스 편집 창이 고른 트랙을 씬 뷰 도형으로 모읍니다. 창이 닫혀 있으면 아무것도 내지 않는다(씬은 읽지 않는다 — 창의 편집 사본을 그린다). */
            static void gatherViewport( const EditorViewportVisualizerArgs& /*args*/, EditorVisualizerDrawList& outDrawList )
            {
                [[maybe_unused]] const bool bPanelOpen = EditorPanelWatch::readPanel<KartTrackPanel>( [&outDrawList]( const KartTrackPanel& panel )
                {
                    panel.appendViewportShapes( outDrawList );
                    return true;
                } );
            }
        };
    } // namespace

    SW_EDITOR_PANEL( KartTrackPanel, KartTrackPanel::kPanelID, EditorPanelCategory::Custom, Extension );
    SW_EDITOR_REGISTER( EditorVisualizerRegistration, KartTrack, { "kartracing.track", KartTrackPanelInternal::kVisualizerOrder }, SW_EDITOR_ICON_NAME( "Map" ), true,
                        SW_LOCKEYREF( "EdKartTrack", "VisualizerLabel" ), SW_LOCKEYREF( "EdKartTrack", "VisualizerTip" ), &KartTrackPanelInternal::gatherViewport );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackCount, "Editor.KartTrackCount", "Tracks of the file open in the Kart Track Editor window", KartTrackPanel, &KartTrackPanel::getTrackCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackLength, "Editor.KartTrackLength", "Centre line length (m) of the track selected in the Kart Track Editor window", KartTrackPanel,
                                   &KartTrackPanel::tryGetTrackLength, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackMarkerCount, "Editor.KartTrackMarkerCount", "Markers (checkpoints, coins, item boxes, boost pads) of the track selected in the Kart Track Editor window",
                                   KartTrackPanel, &KartTrackPanel::getMarkerCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackSelectedAt, "Editor.KartTrackSelectedAt", "Lap fraction of the marker selected in the Kart Track Editor window", KartTrackPanel,
                                   &KartTrackPanel::tryGetSelectedAt, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackPointX, "Editor.KartTrackPointX", "World X of the control point selected in the Kart Track Editor window", KartTrackPanel,
                                   &KartTrackPanel::tryGetPointX, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackViewportLines, "Editor.KartTrackViewportLines", "Scene view line segments the kartracing.track visualizer draws for the track selected in the Kart Track Editor window",
                                   KartTrackPanel, &KartTrackPanel::getViewportLineCount, Simulation );
    SW_AUTOMATION_ANY_PANEL_WATCH( editorKartTrackValidation, "Editor.KartTrackValidation", "CatalogValidationState name of the last game-loader check of the Kart Track Editor window", KartTrackPanel,
                                   &KartTrackPanel::getValidationState, Simulation );

    KartTrackPanel::KartTrackPanel()
        : CatalogDomainPanel( CatalogPanelDesc{ kInitialSize, "kartTrack", EditorWidth::columns( kListColumns ) } )
        , _model{ getDocumentCommandStack(), SW_DELEGATE_FUNCTION( CatalogDocument::InteractionDelegate, &EditorWidgets::getEditInteraction ) } // 기반이 먼저 섰다 — 편집이 이 창의 문서 스택에 오른다
        , _timelineState{}
        , _mapState{}
        , _selectedMarker{}
        , _selectedSurface{}
        , _previewAt{ 0.0 }
        , _selectedTrack{ constant::InvalidIndex::kInt32 }
        , _selectedPoint{ 0 }
    {
    }

    const KartTrackEditModel::Row* KartTrackPanel::findSelectedTrack() const
    {
        return _selectedTrack >= 0 ? _model.findTrack( static_cast<uint32>( _selectedTrack ) ) : nullptr;
    }

    const KartTrackEditModel::Row::MarkerRow* KartTrackPanel::findSelectedMarker() const
    {
        const KartTrackEditModel::Row* pTrack    = findSelectedTrack();
        const bool                     bSelected = pTrack != nullptr && _selectedMarker.has_value() && *_selectedMarker < pTrack->_listMarker.size();
        return bSelected ? &pTrack->_listMarker[*_selectedMarker] : nullptr;
    }

    bool KartTrackPanel::tryGetTrackLength( float32& outValue ) const
    {
        if ( findSelectedTrack() == nullptr )
            return false;
        outValue = _model.getTrackLength( static_cast<uint32>( _selectedTrack ) );
        return true;
    }

    uint32 KartTrackPanel::getMarkerCount() const
    {
        const KartTrackEditModel::Row* pTrack = findSelectedTrack();
        return pTrack != nullptr ? static_cast<uint32>( pTrack->_listMarker.size() ) : 0;
    }

    bool KartTrackPanel::tryGetSelectedAt( float32& outValue ) const
    {
        const KartTrackEditModel::Row::MarkerRow* pMarker = findSelectedMarker();
        if ( pMarker == nullptr )
            return false;
        outValue = pMarker->_at;
        return true;
    }

    bool KartTrackPanel::tryGetPointX( float32& outValue ) const
    {
        if ( findSelectedTrack() == nullptr )
            return false;
        const vector<float3>& listPoint = _model.getCatalog().getAt( static_cast<size_t>( _selectedTrack ) )._listControlPoint;
        if ( _selectedPoint >= listPoint.size() )
            return false;
        outValue = listPoint[_selectedPoint]._x;
        return true;
    }

    uint32 KartTrackPanel::getViewportLineCount() const
    {
        // 시각화가 모으는 그 함수로 센다 — 감시 값을 읽을 때만 돈다
        EditorVisualizerDrawList drawList;
        appendViewportShapes( drawList );
        return static_cast<uint32>( drawList._listLine.size() );
    }

    void KartTrackPanel::appendViewportShapes( EditorVisualizerDrawList& outDrawList ) const
    {
        const KartTrackEditModel::Row* pTrack = findSelectedTrack();
        if ( pTrack == nullptr || pTrack->_path.isValid() == false )
            return;
        const KartTrack& path = pTrack->_path;
        const float3     lift{ 0.0f, kViewportLift, 0.0f };

        // 중심선 — 달리는 길의 꺾은선 그대로다
        EditorVisualizerLine centerLine{};
        centerLine._colorRole = EditorVisualizerColorRole::ColliderWire;
        vector<float3> listLoop;
        listLoop.reserve( path.getSpline().getTablePoints().size() );
        for ( const SplinePath::TablePoint& point : path.getSpline().getTablePoints() )
        {
            listLoop.push_back( point._position + lift );
        }
        outDrawList.addLoop( listLoop.data(), static_cast<uint32>( listLoop.size() ), centerLine );

        // 결승선(0 번)과 체크포인트 문
        EditorVisualizerLine gateLine{};
        gateLine._colorRole = EditorVisualizerColorRole::CameraWire;
        for ( int32 gate = 0; gate <= path.getCheckpointCount(); ++gate )
        {
            gateLine._from = path.getGate( gate )._left + lift;
            gateLine._to   = path.getGate( gate )._right + lift;
            outDrawList.addLine( gateLine );
        }

        // 조절점 — 세운 기둥으로 보인다
        EditorVisualizerLine postLine{};
        postLine._colorRole = EditorVisualizerColorRole::SelectionOutline;
        for ( const float3& point : path.getSpline().getControlPoints() )
        {
            postLine._from = point;
            postLine._to   = point + float3{ 0.0f, kViewportPost, 0.0f };
            outDrawList.addLine( postLine );
        }
    }

    void KartTrackPanel::onDomainDocumentLoaded()
    {
        _selectedTrack = _model.getTrackCount() == 0 ? constant::InvalidIndex::kInt32 : 0;
        _selectedPoint = 0;
        _previewAt     = 0.0;
        _selectedMarker.reset();
        _selectedSurface.reset();
    }

    void KartTrackPanel::drawCatalogList()
    {
        for ( uint32 track = 0; track < _model.getTrackCount(); ++track )
        {
            const KartTrackDef&  def = _model.getCatalog().getAt( track );
            const ScopedEditorID idScope( static_cast<int32>( track ) );
            if ( EditorWidgets::drawSelectable( { def._id.c_str(), _selectedTrack == static_cast<int32>( track ) } ) && _selectedTrack != static_cast<int32>( track ) )
            {
                _selectedTrack = static_cast<int32>( track );
                _selectedPoint = 0;
                _selectedMarker.reset();
                _selectedSurface.reset();
            }
            EditorAutomationTags::recordFormat( "kartTrack.track.%#", def._id.c_str() ); // 시나리오가 트랙을 고른다
        }
    }

    void KartTrackPanel::drawCatalogEditor()
    {
        if ( drawLoadFailure() )
            return;
        if ( findSelectedTrack() == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdKartTrack", "PickTrackHint" ) );
            return;
        }
        // 편집 명령은 행과 길을 다시 짓는다 — 구역마다 트랙을 번호로 다시 찾고, 명령을 부른 구역은 그 뒤에 앞서 읽은 행을 쓰지 않는다.
        const uint32        track = static_cast<uint32>( _selectedTrack );
        const KartTrackDef& def   = _model.getCatalog().getAt( track );
        ImGui::TextUnformatted( def._name.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s %.1f m   %s %u", SW_LOCKEY( "EdKartTrack", "Length" ), static_cast<float64>( _model.getTrackLength( track ) ), SW_LOCKEY( "EdKartTrack", "Points" ),
                             static_cast<uint32>( def._listControlPoint.size() ) );
        drawTrackMap( track );
        ImGui::SeparatorText( SW_LOCKEY( "EdKartTrack", "LapHeader" ) );
        drawLapTimeline( track );
        drawMarkerBar( track );
    }

    void KartTrackPanel::drawTrackMap( uint32 track )
    {
        const KartTrackEditModel::Row* pTrack    = _model.findTrack( track );
        const vector<float3>&          listPoint = _model.getCatalog().getAt( track )._listControlPoint;
        if ( pTrack == nullptr || listPoint.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdKartTrack", "SceneSplineHint" ) ); // 조절점이 없는 트랙은 씬의 스플라인을 달린다
            return;
        }
        _selectedPoint = MathUtil::min( _selectedPoint, static_cast<uint32>( listPoint.size() ) - 1 );

        // 지도는 지면(월드 X 가 가로, Z 가 세로)이고 모든 조절점을 담는다. 여유는 조절점을 밖으로 끌 자리다.
        float2 viewMin{ listPoint.front()._x, listPoint.front()._z };
        float2 viewMax = viewMin;
        for ( const float3& point : listPoint )
        {
            viewMin._x = MathUtil::min( viewMin._x, point._x );
            viewMin._y = MathUtil::min( viewMin._y, point._z );
            viewMax._x = MathUtil::max( viewMax._x, point._x );
            viewMax._y = MathUtil::max( viewMax._y, point._z );
        }
        const float32 pad = MathUtil::max( MathUtil::max( viewMax._x - viewMin._x, viewMax._y - viewMin._y ), kMapMinExtent ) * kMapPadRatio;
        viewMin           = float2{ viewMin._x - pad, viewMin._y - pad };
        viewMax           = float2{ viewMax._x + pad, viewMax._y + pad };

        optional<uint32> movedPoint;
        float2           movedPosition{};
        {
            EditorPlaneCanvas canvas( "##kartTrackMap", EditorHeight::lines( kMapLines ), viewMin, viewMax, _mapState );
            canvas.drawGrid( "kartTrack.map" );
            const KartTrack& path = pTrack->_path;
            if ( path.isValid() )
            {
                // 중심선은 달리는 길의 꺾은선(호 길이 표) 그대로다 — 마지막 점에서 첫 점으로 닫힌다
                const vector<SplinePath::TablePoint>& listTable = path.getSpline().getTablePoints();
                const uint32                          lineColor = ImGui::GetColorU32( ImGuiCol_PlotLines );
                for ( size_t index = 0; index < listTable.size(); ++index )
                {
                    const float3& from = listTable[index]._position;
                    const float3& to   = listTable[( index + 1 ) % listTable.size()]._position;
                    canvas.drawLine( float2{ from._x, from._z }, float2{ to._x, to._z }, lineColor, kCenterLineSize );
                }
                // 결승선(0 번)과 체크포인트 문, 그 밖의 표지는 놓인 자리의 원
                const uint32 gateColor = ImGui::GetColorU32( ImGuiCol_CheckMark );
                for ( int32 gate = 0; gate <= path.getCheckpointCount(); ++gate )
                {
                    const KartTrack::Gate& item = path.getGate( gate );
                    canvas.drawLine( float2{ item._left._x, item._left._z }, float2{ item._right._x, item._right._z }, gateColor, 1.0f );
                }
                const uint32 markerColor = ImGui::GetColorU32( ImGuiCol_PlotHistogram );
                for ( const KartTrackEditModel::Row::MarkerRow& marker : pTrack->_listMarker )
                {
                    if ( marker._type == KartMarkerType::Checkpoint )
                        continue;
                    const float3 position = path.sample( marker._at * path.getLength() ).makePoint( marker._offset );
                    canvas.drawCircle( float2{ position._x, position._z }, kMarkerRadius, markerColor );
                }
            }
            for ( uint32 point = 0; point < static_cast<uint32>( listPoint.size() ); ++point )
            {
                const EditorPlaneCanvas::HandleResult handle = canvas.drawHandle( static_cast<int32>( point ), float2{ listPoint[point]._x, listPoint[point]._z }, point == _selectedPoint );
                EditorAutomationTags::recordFormat( "kartTrack.point.%#", point ); // 시나리오가 조절점을 끈다
                if ( handle._bPressed )
                    _selectedPoint = point; // 보기만 바꾼다 — 기록하지 않는다
                if ( handle._bReleased )
                {
                    movedPoint    = point;
                    movedPosition = handle._position;
                }
            }
        }
        if ( movedPoint.has_value() )
        {
            reportEdit( _model.setPointPosition( track, *movedPoint, movedPosition._x, movedPosition._y ) );
            return; // 명령이 카탈로그를 다시 읽어 `listPoint` 가 낡았다
        }

        const float3 selected = listPoint[_selectedPoint]; // 아래 명령이 카탈로그를 다시 읽으므로 사본으로 든다
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartTrack", "AddPoint" ) } ) )
        {
            reportEdit( _model.addPoint( track ) );
            return;
        }
        EditorAutomationTags::record( "kartTrack.addPoint" );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( listPoint.size() <= KartTrackEditModel::kMinPointCount );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartTrack", "RemovePoint" ) } ) )
            {
                reportEdit( _model.removePoint( track, _selectedPoint ) );
                return;
            }
            EditorAutomationTags::record( "kartTrack.removePoint" );
        }
        ImGui::SameLine();
        ImGui::TextDisabled( "%u", _selectedPoint );
        // 고른 조절점의 자리 칸(x · y · z) — 높이(y)는 지도에서 끌 수 없어 여기서 적는다. 런타임 값은 float3 라 정의 꼴로 옮겨 넘긴다(칸 줄은 부른 동안만 읽는다).
        KartTrackPointDef pointValue;
        pointValue._x = selected._x;
        pointValue._y = selected._y;
        pointValue._z = selected._z;
        drawFieldRows( "pointValue", pTrack->_listPoint[_selectedPoint], *KartTrackPointDef::StaticType(), &pointValue );
    }

    void KartTrackPanel::drawLapTimeline( uint32 track )
    {
        const KartTrackEditModel::Row* pTrack = _model.findTrack( track );
        if ( pTrack == nullptr )
            return;
        EditorTimeline timeline;
        timeline._pID              = "##kartTrackLap";
        timeline._time             = _previewAt;
        timeline._snap             = kLapSnap;
        timeline._labelWidth       = EditorWidth::columns( kLabelColumns );
        timeline._pValueFormat     = "%.2f";
        timeline._pTimeLabelFormat = "%.3f";
        timeline._pMark            = "kartTrack.ruler";
        LapTrack                    lapTrack{ *pTrack, _selectedMarker, _selectedSurface };
        const EditorTimelineResult  rulerResult = timeline.drawRuler( _timelineState );
        const EditorTimelineResult  trackResult = timeline.drawTracks( _timelineState, lapTrack );
        const EditorTimelineResult& result      = rulerResult._bTimeChanged != SW_FALSE ? rulerResult : trackResult;
        if ( result._bTimeChanged != SW_FALSE )
            _previewAt = result._time; // 보기만 바꾼다 — 기록하지 않는다. 한 바퀴는 늘 통째로 보인다(확대 · 이동 요청은 받지 않는다)
        applyLapInput( track, lapTrack );
    }

    void KartTrackPanel::applyLapInput( uint32 track, const LapTrack& lapTrack )
    {
        // 고르기는 보기만 바꾼다 — 기록하지 않는다. 표지와 구간은 하나만 고른다(아래 칸 줄이 고른 것 하나의 값이다).
        if ( lapTrack._pressedMarker.has_value() )
        {
            _selectedMarker = *lapTrack._pressedMarker;
            _selectedSurface.reset();
        }
        if ( lapTrack._pressedSurface.has_value() )
        {
            _selectedSurface = *lapTrack._pressedSurface;
            _selectedMarker.reset();
        }
        if ( lapTrack._place.has_value() )
        {
            const optional<uint32> placed = _model.addMarker( track, lapTrack._place->_type, lapTrack._place->_at );
            reportEdit( placed.has_value() );
            if ( placed.has_value() )
            {
                _selectedMarker = *placed;
                _selectedSurface.reset();
            }
            return;
        }
        if ( lapTrack._placeSurfaceAt.has_value() )
        {
            const optional<uint32> placed = _model.addSurface( track, *lapTrack._placeSurfaceAt, kNewSurfaceSpan );
            reportEdit( placed.has_value() );
            if ( placed.has_value() )
            {
                _selectedSurface = *placed;
                _selectedMarker.reset();
            }
            return;
        }
        const bool bKeysMoved = lapTrack._keysDelta != 0.0f && _selectedMarker.has_value();
        if ( bKeysMoved )
            reportEdit( _model.moveMarker( track, *_selectedMarker, lapTrack._keysDelta ) );
        else if ( lapTrack._drag.has_value() )
            reportEdit( _model.moveSurfaceEdge( track, lapTrack._drag->_surface, lapTrack._drag->_target, lapTrack._drag->_deltaAt, kMinSurfaceSpan ) );
    }

    void KartTrackPanel::drawMarkerBar( uint32 track )
    {
        if ( findSelectedMarker() == nullptr )
            _selectedMarker.reset(); // 되돌리기 · 다른 트랙으로 사라진 표지
        const KartTrackEditModel::Row* pTrack        = _model.findTrack( track );
        const bool                     bSurfaceAlive = pTrack != nullptr && _selectedSurface.has_value() && *_selectedSurface < pTrack->_listSurface.size();
        if ( bSurfaceAlive == false )
            _selectedSurface.reset();
        const KartTrackEditModel::Row::MarkerRow* pMarker = findSelectedMarker();
        // 원소 · 칸 이름은 데이터 철자다
        if ( pMarker != nullptr )
            ImGui::Text( "%s   at %.3f", EnumNameCache::getEnumName( pMarker->_type ), static_cast<float64>( pMarker->_at ) );
        else if ( bSurfaceAlive )
            ImGui::Text( "Surface   %.3f - %.3f", static_cast<float64>( pTrack->_listSurface[*_selectedSurface]._from ), static_cast<float64>( pTrack->_listSurface[*_selectedSurface]._to ) );
        else
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdKartTrack", "PickMarkerHint" ) );

        bool bRemoveMarker  = false;
        bool bRemoveSurface = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( pMarker == nullptr );
            bRemoveMarker                          = EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartTrack", "RemoveMarker" ) } );
            EditorAutomationTags::record( "kartTrack.removeMarker" );
        }
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bSurfaceAlive == false );
            bRemoveSurface                         = EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdKartTrack", "RemoveSurface" ) } );
            EditorAutomationTags::record( "kartTrack.removeSurface" );
        }
        // 뺀 것 뒤의 번호가 하나씩 당겨진다 — 고름을 푼다. 명령이 행을 다시 지었으니 이 프레임에는 칸 줄을 그리지 않는다.
        if ( bRemoveMarker && _selectedMarker.has_value() )
        {
            const bool bRemoved = _model.removeMarker( track, *_selectedMarker );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedMarker.reset();
            return;
        }
        if ( bRemoveSurface && _selectedSurface.has_value() )
        {
            const bool bRemoved = _model.removeSurface( track, *_selectedSurface );
            reportEdit( bRemoved );
            if ( bRemoved )
                _selectedSurface.reset();
            return;
        }

        // 나머지 칸은 런타임 정의의 반사 칸 줄이다 — 정의에 칸을 더하면 줄이 생긴다(체크포인트는 `at` 하나라 줄이 없다)
        if ( _selectedMarker.has_value() )
        {
            const optional<CatalogFieldSource> params = _model.findMarkerParams( track, *_selectedMarker );
            if ( params.has_value() )
                drawFieldRows( "markerValue", params->_element, *params->_pType, params->_pValue );
        }
        else if ( _selectedSurface.has_value() )
        {
            const optional<CatalogFieldSource> params = _model.findSurfaceParams( track, *_selectedSurface );
            if ( params.has_value() )
                drawFieldRows( "surfaceValue", params->_element, *params->_pType, params->_pValue );
        }
    }
} // namespace sw::editor
