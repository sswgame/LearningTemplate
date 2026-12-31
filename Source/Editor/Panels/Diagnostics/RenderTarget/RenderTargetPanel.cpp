#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderTarget/RenderTargetPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( RenderTargetPanel, "Render Targets", "Shows the render targets of the current frame", EditorPanelCategory::Rendering, 90, SW_EDITOR_ICON_NAME( "Texture" ) );

    namespace
    {
        constexpr float32 kZoomSliderColumns          = 21.0f; ///< 글자 칸 수
        constexpr float32 kDepthPlaneColumns          = 24.0f;
        constexpr float32 kMinDepthPlane              = 0.001f; ///< 깊이 보기의 근 · 원 평면 칸의 범위
        constexpr float32 kMaxDepthPlane              = 100000.0f;
        constexpr float32 kRenderTargetFallbackAspect = 16.0f / 9.0f;
        constexpr float32 kMinPreviewAspect           = 0.001f;

        /// @brief 목록 열의 너비입니다. 이름이 길어도(GBufferAlbedo) 잘리지 않을 만큼 잡습니다.
        constexpr float32 kListColumns      = 29.0f;    ///< 목록 폭(글자 칸 수)
        constexpr float32 kExposureColumns  = 18.0f;    ///< 노출 슬라이더 폭(글자 칸 수)
        constexpr float32 kStopComboColumns = 30.0f;    ///< 멈춤 지점 콤보 폭(글자 칸 수) — 패스 이름이 들어간다
        constexpr float32 kRangeColumns     = 24.0f;    ///< 고정 범위 입력 폭(글자 칸 수)
        constexpr float32 kRangeDragSpeed   = 0.01f;    ///< 고정 범위 끌기 한 픽셀의 값
        constexpr float32 kRangeLimit       = 65504.0f; ///< 고정 범위 입력의 끝 — 반정밀도 실수의 최댓값(HDR 타깃이 담을 수 있는 값)
        constexpr float32 kHistogramLines   = 4.0f;     ///< 분포 막대의 높이(글자 줄 수)
    } // namespace

    RenderTargetPanel::RenderTargetPanel()
        : EditorPanel( EditorPanelOpenState::Closed, kInitialSize )
        , _viewModel{}
        , _viewState{}
        , _probe{}
        , _passOutputGrid{}
        , _searchFilter{}
        , _previewZoom{ 0.0f } // 0 = 창에 맞춤
        , _bPassOutputsShown{ SW_FALSE }
    {
    }

    void RenderTargetPanel::shutdown()
    {
        _viewModel.shutdown();
        _passOutputGrid.shutdown();
    }

    bool RenderTargetPanel::isSelectedDepth() const
    {
        const RenderTargetInfo* pSelected = _viewState.findSelected();
        return pSelected != nullptr && pSelected->_bDepth != SW_FALSE;
    }

    uint32 RenderTargetPanel::getSelectedPassUseCount() const
    {
        const RenderTargetInfo* pSelected = _viewState.findSelected();
        return pSelected != nullptr ? static_cast<uint32>( pSelected->_listProducer.size() + pSelected->_listConsumer.size() ) : 0u;
    }

    void RenderTargetPanel::drawToolbar()
    {
        constexpr float32 kSearchColumns = 37.0f; ///< 검색 칸의 글자 칸 수
        EditorWidgets::drawSearchField( "##rtsearch", _searchFilter, SW_LOCKEY( "EditorRenderTarget", "SearchHint" ), EditorWidth::columns( kSearchColumns ) );
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Targets", TextArgumentList().addInteger( "targetCount", static_cast<int64>( _viewState._listTarget.size() ) ) ).c_str() );

        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "Zoom" ) );
        EditorChrome::setNextItemWidthColumns( kZoomSliderColumns );
        // 0 = 창에 맞춤. 원본 해상도로 보고 싶을 때만 배율을 준다(1:1 픽셀 검사).
        EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Zoom" ), &_previewZoom, 0.0f, 2.0f, _previewZoom <= 0.0f ? "fit" : "%.2fx" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "ZoomTip" ) );

        // 채널 · 깊이 · 픽셀 값은 CPU 로 읽은 스냅샷이다. 다시 읽기는 GPU 를 기다리므로 누를 때(또는 Auto 간격)만 한다.
        if ( EditorWidgets::drawInlineButton( EditorWidgets::ButtonDesc::labeled( EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Refresh" ), SW_LOCKEY( "EditorRenderTarget", "RefreshTip" ) ) ) )
            _viewModel.requestRefresh();
        EditorAutomationTags::record( "renderTargets.refresh" );
        bool bAuto = _viewState._bAutoRefresh != SW_FALSE;
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Auto" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Auto" ), &bAuto } ) )
            _viewModel.setAutoRefresh( bAuto );
        EditorAutomationTags::record( "renderTargets.auto" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "AutoRefreshTip" ) );

        EditorChrome::sameLineIfFits( ImGui::GetFrameHeight() );
        if ( EditorWidgets::drawButton( { EditorButtonType::Icon, "##passOutputs", _bPassOutputsShown != SW_FALSE, SW_EDITOR_ICON( "ViewTiles" ), SW_LOCKEY( "EditorRenderTarget", "PassOutputsTip" ) } ) )
        {
            _bPassOutputsShown = _bPassOutputsShown != SW_FALSE ? SW_FALSE : SW_TRUE;
            if ( _bPassOutputsShown == SW_FALSE )
                _passOutputGrid.shutdown();
        }
        EditorAutomationTags::record( "renderTargets.passOutputs" );
    }

    void RenderTargetPanel::drawTargetList()
    {
        const EditorListFilter filter{ _searchFilter.c_str() };

        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##rtlist", EditorSize{ EditorWidth::columns( kListColumns ), EditorHeight::inherit() }, ImGuiChildFlags_Borders );
        uint32                  shownCount = 0;
        for ( const RenderTargetInfo& info : _viewState._listTarget )
        {
            // 포맷 이름으로도 찾을 수 있어야 한다. "이 파이프라인의 HDR 타깃이 뭐지" 가 실제로 나오는 질문이다.
            const string_view formatName{ EnumNameCache::getEnumName( info._format ) };
            if ( filter.matchesAny( { string_view{ info._name }, formatName } ) == false )
                continue;

            ++shownCount;
            const bool bSelected = ( info._name == _viewState._selectedName );
            if ( EditorWidgets::drawSelectable( { info._name.c_str(), bSelected } ) )
                _viewModel.selectTarget( info._name );
            EditorAutomationTags::recordFormat( "renderTargets.row.%#", info._name );

            if ( info._bDepth != SW_FALSE )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "(depth)" );
            }
            else if ( info._bPresented != SW_FALSE )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "(screen)" );
            }
        }

        if ( _viewState._listTarget.empty() )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "NoTargets" ) );
        else if ( shownCount == 0 )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "NoFilterMatch" ) );
    }

    void RenderTargetPanel::drawViewControls( const RenderTargetInfo& selected )
    {
        // 밉이 여럿인 타깃만 밉을 고른다(읽기는 그 밉을 CPU 로 — 언리얼 `vis <RT> <mip>`).
        if ( selected._mipCount > 1 )
        {
            EditorWidgets::drawInlineLabel( SW_LOCKEY( "EditorRenderTarget", "MipLabel" ) );
            EditorChrome::setNextItemWidthColumns( kMipColumns );
            int32 mip = static_cast<int32>( _viewState._mip );
            if ( EditorWidgets::sliderInt( SW_WIDGET_ID( "##Mip" ), &mip, 0, static_cast<int32>( selected._mipCount ) - 1 ) )
                _viewModel.setMip( static_cast<uint32>( mip ) );
            EditorAutomationTags::record( "renderTargets.mip" );
            ImGui::SameLine();
            ImGui::TextDisabled( "%ux%u", MathUtil::getMipExtent( selected._width, _viewState._mip ), MathUtil::getMipExtent( selected._height, _viewState._mip ) );
        }
        if ( selected._bDepth != SW_FALSE )
        {
            // 깊이는 한 채널이다. 원근 깊이는 먼 쪽에 몰려 있어 그대로 보면 거의 흰색이라, 거리로 되돌리고 화면의 범위로 늘린다.
            const RenderTargetViewParams& viewParams = _viewState._viewParams;
            bool                          bLinearize = viewParams._bLinearizeDepth != SW_FALSE;
            bool                          bAutoRange = viewParams._bAutoDepthRange != SW_FALSE;
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "Linearize" ), &bLinearize } ) )
                _viewModel.setLinearizeDepth( bLinearize );
            EditorAutomationTags::record( "renderTargets.linearize" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "LinearizeTip" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "AutoRange" ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EdLabel", "AutoRange" ), &bAutoRange } ) )
                _viewModel.setAutoDepthRange( bAutoRange );
            EditorAutomationTags::record( "renderTargets.autoRange" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "AutoRangeTip" ) );
            if ( bLinearize )
            {
                ImGui::SameLine();
                EditorWidgets::drawInlineLabel( SW_LOCKEY( "EdField", "NearFar" ) );
                EditorChrome::setNextItemWidthColumns( kDepthPlaneColumns );
                float32 arrPlane[2]{ viewParams._nearPlane, viewParams._farPlane };
                if ( EditorWidgets::dragFloat2( SW_WIDGET_ID( "##NearFar" ), arrPlane, EditorWidgets::kDefaultDragSpeed, kMinDepthPlane, kMaxDepthPlane, "%.3f" ) )
                    _viewModel.setDepthPlanes( arrPlane[0], arrPlane[1] );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "NearFarTip" ) );
            }
            if ( hasSnapshot() )
            {
                ImGui::SameLine();
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Range", TextArgumentList().addDecimal( "snapshotDepthRangeX", static_cast<float64>( _viewState._snapshotDepthRange._x ), 3 ).addDecimal( "snapshotDepthRangeY", static_cast<float64>( _viewState._snapshotDepthRange._y ), 3 ) ).c_str() );
            }
            return;
        }

        for ( uint32 channelIndex = 0; channelIndex < kEnumCount<RenderTargetChannel>; ++channelIndex )
        {
            const RenderTargetChannel channel = static_cast<RenderTargetChannel>( channelIndex );
            if ( channelIndex > 0 )
                EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( RenderTargetViewParams::getChannelLabel( channel ) ) );
            if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, RenderTargetViewParams::getChannelLabel( channel ), nullptr, _viewState._viewParams._channel == channel } ) )
                _viewModel.setChannel( channel );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "ChannelTip" ) );
            EditorAutomationTags::recordFormat( "renderTargets.channel.%#", RenderTargetViewParams::getChannelLabel( channel ) );
        }
        // 노출(EV): HDR 타깃(장면 색 · HDR 장면 출력 RT)의 1 넘는 값을 내려 보고 어두운 값을 올려 본다. 0 이 아니면 CPU 스냅숏으로 보인다.
        ImGui::SameLine();
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EditorRenderTarget", "ExposureLabel" ) );
        EditorChrome::setNextItemWidthColumns( kExposureColumns );
        float32 exposure = _viewState._viewParams._exposure;
        if ( EditorWidgets::sliderFloat( SW_WIDGET_ID( "##Exposure" ), &exposure, -RenderTargetViewParams::kMaxExposure, RenderTargetViewParams::kMaxExposure, "%+.1f EV" ) )
            _viewModel.setExposure( exposure );
        _viewModel.setExposureDragging( ImGui::IsItemActive() ); // 끄는 동안은 분포를 다시 세지 않는다
        EditorAutomationTags::record( "renderTargets.exposure" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "ExposureTip" ) );
    }

    void RenderTargetPanel::drawValueRangeControls()
    {
        // 값 범위 고정(RenderDoc 텍스처 보기의 범위): 그 범위를 검정 ~ 흰색으로 본다. 켤 때는 지금 분포의 범위에서 시작한다(깊이 거리는 0..1 이 아니다).
        const RenderTargetViewParams& viewParams = _viewState._viewParams;
        bool                          bFixed     = viewParams._bFixedRange != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorRenderTarget", "FixedRange" ), &bFixed } ) )
        {
            if ( bFixed && _viewState._bHasHistogram != SW_FALSE )
                _viewModel.setValueRange( _viewState._histogram._low, _viewState._histogram._high );
            _viewModel.setFixedRange( bFixed );
        }
        EditorAutomationTags::record( "renderTargets.fixedRange" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "FixedRangeTip" ) );
        if ( bFixed == false )
            return;
        ImGui::SameLine();
        EditorChrome::setNextItemWidthColumns( kRangeColumns );
        float32 arrRange[2]{ viewParams._rangeLow, viewParams._rangeHigh };
        if ( EditorWidgets::dragFloat2( SW_WIDGET_ID( "##ValueRange" ), arrRange, kRangeDragSpeed, -kRangeLimit, kRangeLimit, "%.4f" ) )
            _viewModel.setValueRange( arrRange[0], arrRange[1] );
        EditorAutomationTags::record( "renderTargets.valueRange" );
    }

    void RenderTargetPanel::drawHistogram() const
    {
        if ( _viewState._bHasSnapshot == SW_FALSE )
            return;
        // 한 계열이라 범례가 없다. 높이는 가장 많은 칸 기준이고, 아래 줄이 칸의 양 끝 값과 세지 않은 수를 적는다.
        // 다시 세는 동안에는 빈 분포를 그려 높이를 남긴다 — 아래 미리보기가 몇 프레임 올라갔다 내려오지 않는다.
        const bool                   bCounted = _viewState._bHasHistogram != SW_FALSE;
        const RenderTargetHistogram  emptyHistogram{};
        const RenderTargetHistogram& histogram = bCounted ? _viewState._histogram : emptyHistogram;
        float32                      arrHeight[RenderTargetHistogram::kBucketCount];
        for ( uint32 bucket = 0; bucket < RenderTargetHistogram::kBucketCount; ++bucket )
        {
            arrHeight[bucket] = static_cast<float32>( histogram._arrBucket[bucket] );
        }
        const ImVec2 size{ ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight() * kHistogramLines };
        EditorWidgets::plotHistogram( "##rthistogram", arrHeight, static_cast<int32>( RenderTargetHistogram::kBucketCount ), 0, nullptr, 0.0f,
                                      static_cast<float32>( MathUtil::max( histogram._peakCount, 1u ) ), EditorSize::measured( size ) );
        EditorAutomationTags::record( "renderTargets.histogram" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "HistogramTip" ) );
        if ( bCounted == false )
        {
            ImGui::TextDisabled( " " );
            return;
        }
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "Histogram",
                                                    TextArgumentList().addDecimal( "low", static_cast<float64>( histogram._low ), 4 ).addDecimal( "high", static_cast<float64>( histogram._high ), 4 ) )
                                       .c_str() );
        if ( histogram._outsideCount > 0 )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "HistogramOutside", TextArgumentList().addInteger( "count", static_cast<int64>( histogram._outsideCount ) ) ).c_str() );
        }
        if ( histogram._skippedCount > 0 )
        {
            ImGui::SameLine();
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "HistogramSkipped", TextArgumentList().addInteger( "count", static_cast<int64>( histogram._skippedCount ) ) ).c_str() );
        }
    }

    void RenderTargetPanel::drawFrameTimeControls( const RenderTargetInfo& selected )
    {
        // 패스 경계 고르기(프레임 디버거와 같은 우편함): 이 타깃을 쓰는 패스 가운데 하나의 끝까지 그린 그림으로 본다. 렌더 디버거 창에서 드로우 하나까지 고른 지점도 여기 보인다.
        const FrameDebuggerSettings& stop      = _viewState._frameDebugger;
        const bool                   bStopped  = stop._bEnabled != SW_FALSE && stop._stopPass.empty() == false;
        string                       stopLabel = SW_LOCKEY( "EditorRenderTarget", "WholeFrame" );
        if ( bStopped )
            stopLabel = stop._stopDraw == MathUtil::kMaxUInt32 ? stop._stopPass : SW_LOCKEYFORMAT( "EditorRenderTarget", "StopDraw", TextArgumentList().addText( "pass", stop._stopPass.c_str() ).addInteger( "draw", static_cast<int64>( stop._stopDraw ) ) );
        EditorWidgets::drawInlineLabel( SW_LOCKEY( "EditorRenderTarget", "FrameUpTo" ) );
        EditorChrome::setNextItemWidthColumns( kStopComboColumns );
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##FrameUpTo", stopLabel.c_str() ) )
        {
            if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EditorRenderTarget", "WholeFrame" ), bStopped == false } ) )
                _viewModel.setStopAfterPass( string{} );
            for ( const string& producer : selected._listProducer )
            {
                // 깊이로 붙인 패스는 이름 끝에 꼬리가 있다 — 멈춤은 패스 이름으로 듣는다.
                const size_t suffix   = producer.find( RenderTargetInfo::kDepthProducerSuffix );
                const string passName = suffix == string::npos ? producer : producer.substr( 0, suffix );
                if ( EditorWidgets::drawSelectable( { producer.c_str(), bStopped && stop._stopPass == passName } ) )
                    _viewModel.setStopAfterPass( passName );
            }
        }
        EditorAutomationTags::record( "renderTargets.frameUpTo" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderTarget", "FrameUpToTip" ) );
    }

    void RenderTargetPanel::inspectHoveredPixel( const float2& imageMin, const float2& imageSize )
    {
        if ( ImGui::IsItemHovered() == false || hasSnapshot() == false )
            return;
        const ImVec2 mouse = ImGui::GetMousePos();
        if ( _viewModel.inspectPixel( float2{ mouse.x - imageMin._x, mouse.y - imageMin._y }, imageSize, _probe ) == false )
            return;

        const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip();
        if ( tooltip.isOpen() == false )
            return;
        ImGui::Text( "(%d, %d)", _probe._texel._x, _probe._texel._y );
        if ( _probe._bDepth != SW_FALSE )
        {
            ImGui::Text( "%s %.6f", SW_LOCKEY( "EditorRenderTarget", "DepthLabel" ), static_cast<float64>( _probe._value._x ) );
            ImGui::Text( "%s %.3f", SW_LOCKEY( "EditorRenderTarget", "LinearLabel" ), static_cast<float64>( _probe._linearDepth ) );
        }
        else
        {
            // G버퍼 첨부면 채널을 명세의 뜻으로 이름 짓고 푼 값을 잇는다(ViewModel 이 셰이더 읽기와 같은 식으로 풀었다).
            const float32 arrValue[4]{ _probe._value._x, _probe._value._y, _probe._value._z, _probe._value._w };
            const utf8*   arrLabel[4]{ "R", "G", "B", "A" };
            for ( uint32 channelIndex = 0; channelIndex < _probe._channelCount && channelIndex < 4; ++channelIndex )
            {
                const utf8* pMeaning = _probe._arrMeaning[channelIndex];
                ImGui::Text( "%s %.4f%s%s", arrLabel[channelIndex], static_cast<float64>( arrValue[channelIndex] ), pMeaning != nullptr ? "  " : "",
                             pMeaning != nullptr ? pMeaning : "" );
            }
            if ( _probe._bGBuffer != SW_FALSE )
            {
                ImGui::Separator();
                for ( const GBufferDecodedValue& decoded : _probe._listDecodedValue )
                {
                    if ( decoded._componentCount == 3 )
                    {
                        ImGui::Text( "%s (%.3f, %.3f, %.3f)", decoded._pName, static_cast<float64>( decoded._value._x ), static_cast<float64>( decoded._value._y ),
                                     static_cast<float64>( decoded._value._z ) );
                    }
                    else
                    {
                        ImGui::Text( "%s %.3f", decoded._pName, static_cast<float64>( decoded._value._x ) );
                    }
                }
                ImGui::TextDisabled( "G-buffer layout v%u", GBufferLayout::kVersion );
            }
        }
    }

    void RenderTargetPanel::drawPreview()
    {
        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##rtpreview", EditorSize::inherit(), ImGuiChildFlags_Borders );

        const RenderTargetInfo* pSelected = _viewState.findSelected();
        if ( pSelected == nullptr )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "PickTargetHint" ) );
            return;
        }

        ImGui::TextUnformatted( pSelected->_name.c_str() );
        ImGui::SameLine();
        ImGui::TextDisabled( "%ux%u  %s", pSelected->_width, pSelected->_height,
                             EnumNameCache::getEnumName( pSelected->_format ) );
        // 생산자 · 소비자 · 수명(파이프라인 순서의 패스 번호) — 이 그림을 누가 쓰고 누가 읽는지로 그래픽 문제를 거슬러 찾는다.
        const auto joinPasses = []( const vector<string>& listPass ) -> string
        {
            return listPass.empty() ? string( "-" ) : StringUtil::join( listPass, ", " );
        };
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "Producers", TextArgumentList().addText( "passes", joinPasses( pSelected->_listProducer ) ) ).c_str() );
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "Consumers", TextArgumentList().addText( "passes", joinPasses( pSelected->_listConsumer ) ) ).c_str() );
        if ( pSelected->_firstPass.has_value() && pSelected->_lastPass.has_value() ) // 쓰는 패스가 없는 첨부는 수명 줄이 없다
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderTarget", "Lifetime",
                                                        TextArgumentList().addInteger( "firstPass", static_cast<int64>( *pSelected->_firstPass ) ).addInteger( "lastPass", static_cast<int64>( *pSelected->_lastPass ) ) )
                                           .c_str() );
        }

        drawFrameTimeControls( *pSelected );

        const bool bDepth     = pSelected->_bDepth != SW_FALSE;
        const bool bDecodable = RenderTargetReadback::isDecodableFormat( pSelected->_format, bDepth );
        if ( bDecodable )
        {
            drawViewControls( *pSelected );
            drawValueRangeControls();
            drawHistogram();
        }

        // 마지막으로 읽은 픽셀 값 줄. 미리보기 밖으로 나가도 남아 값을 옮겨 적을 수 있다.
        const int2&   probedTexel = _viewState._probedTexel;
        const float4& probedPixel = _viewState._probedPixel;
        if ( _viewState._bProbedPixel != SW_FALSE )
        {
            if ( bDepth )
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "PixelDepth", TextArgumentList().addInteger( "probedTexelX", static_cast<int64>( probedTexel._x ) ).addInteger( "probedTexelY", static_cast<int64>( probedTexel._y ) ).addDecimal( "probedPixelX", static_cast<float64>( probedPixel._x ), 6 ) ).c_str() );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "Pixel", TextArgumentList().addInteger( "probedTexelX", static_cast<int64>( probedTexel._x ) ).addInteger( "probedTexelY", static_cast<int64>( probedTexel._y ) ).addDecimal( "probedPixelX", static_cast<float64>( probedPixel._x ), 4 ).addDecimal( "probedPixelY", static_cast<float64>( probedPixel._y ), 4 ).addDecimal( "probedPixelZ", static_cast<float64>( probedPixel._z ), 4 ).addDecimal( "probedPixelW", static_cast<float64>( probedPixel._w ), 4 ) ).c_str() );
        }

        // 색 그대로(RGBA · 노출 0 · 밉 0)는 GPU 텍스처를 그대로 보인다(매 프레임 최신). 깊이 · 채널 하나 · 노출 · 다른 밉은 CPU 스냅샷으로 만든 이미지다.
        const bool bLive      = _viewState._viewParams.needsSnapshotImage( bDepth ) == false && _viewState._mip == 0;
        void*      pTextureID = bLive ? _viewState._pLiveTextureID : _viewState._pSnapshotTextureID;
        if ( pTextureID == nullptr )
        {
            if ( bLive )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "RegisterFailed" ) );
            else if ( bDecodable == false )
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "FormatNotReadable" ) );
            else
                ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderTarget", "ReadingTarget" ) );
            return;
        }

        const ImVec2  avail  = ImGui::GetContentRegionAvail();
        const float32 aspect = ( pSelected->_height > 0 )
                                 ? ( static_cast<float32>( pSelected->_width ) / static_cast<float32>( pSelected->_height ) )
                                 : kRenderTargetFallbackAspect;

        float32 drawWidth  = 0.0f;
        float32 drawHeight = 0.0f;
        if ( _previewZoom <= 0.0f )
        {
            // 창에 맞춘다. 가로 · 세로 중 먼저 걸리는 쪽에 맞춰야 비율이 유지된다.
            drawWidth  = MathUtil::max( avail.x, 1.0f );
            drawHeight = drawWidth / MathUtil::max( aspect, kMinPreviewAspect );
            if ( drawHeight > avail.y && avail.y > 1.0f )
            {
                drawHeight = avail.y;
                drawWidth  = drawHeight * aspect;
            }
        }
        else
        {
            drawWidth  = static_cast<float32>( pSelected->_width ) * _previewZoom;
            drawHeight = static_cast<float32>( pSelected->_height ) * _previewZoom;
        }

        const ImVec2 imageMin = ImGui::GetCursorScreenPos();
        EditorWidgets::image( pTextureID, EditorSize::measured( drawWidth, drawHeight ) );
        EditorAutomationTags::record( "renderTargets.preview" );
        inspectHoveredPixel( float2{ imageMin.x, imageMin.y }, float2{ drawWidth, drawHeight } );
    }

    void RenderTargetPanel::drawContent()
    {
        gatherViewState( _viewModel, _viewState );

        drawToolbar();
        ImGui::Separator();
        drawTargetList();
        ImGui::SameLine();
        if ( _bPassOutputsShown == SW_FALSE )
        {
            drawPreview();
            return;
        }
        if ( const optional<string> clickedTarget = _passOutputGrid.draw() )
        {
            _viewModel.selectTarget( *clickedTarget );
            _bPassOutputsShown = SW_FALSE;
            _passOutputGrid.shutdown();
        }
    }
} // namespace sw::editor
