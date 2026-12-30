/**
 * @file HousingPlotVisualizer.cpp
 * @brief 뷰포트 시각화 housing.plot(툴바 "Plots")을 구현합니다. 씬의 하우징 부지마다 경계 · 칸 · id 와 크기를 씬 뷰 도형 값으로 모읍니다(그리기는 `EditorViewportVisualizer::drawAll`).
 * @details 플레이 전에도 그린다(부지를 놓을 자리를 고를 때 보인다 — 언리얼 Landscape 구역 선 · 유니티 Gizmos.DrawWireCube 자리). 칸 선은 옅은 토큰, 경계는 진한 토큰이고
 *          같은 씬의 다른 부지와 겹침은 맵 검사(`Source/Dev/Features/Housing/HousingPlotComponentDevCommands.cpp` 의 `validatePlot`)가 알린다 — 여기서는 판정하지 않고 그리기만 한다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

namespace sw
{
    // Housing 키트의 글(에디터 현지화 폴더의 `plugins/housing/`) — 이 모듈이 올라온 동안 조회 사슬에 든다. 에디터 모듈이라 배포 팩에 담지 않는다(언리얼 플러그인 현지화 타깃)
    SW_STATIC_REGISTRATION( LocalizationModuleProject, HousingKit, "editor/localization/plugins/housing/housing.locproject.xml" );
} // namespace sw

namespace sw::editor
{
    namespace
    {
        struct HousingPlotVisualizerInternal
        {
            /** @brief 칸 선을 그리는 부지 한 변의 칸 수 상한입니다 — 넘으면 경계만 그린다(큰 부지에서 선이 화면을 덮지 않게). */
            static constexpr int32 kMaxGridCells = 64;

            static constexpr float32 kCellThickness   = 1.0f;
            static constexpr float32 kBoundsThickness = 2.0f;

            static EditorVisualizerLine makeLine( const float3& from, const float3& to, EditorThemeColorKey themeKey, float32 thickness )
            {
                EditorVisualizerLine line{};
                line._from      = from;
                line._to        = to;
                line._thickness = thickness;
                line._colorRole = EditorVisualizerColorRole::ThemeToken;
                line._themeKey  = themeKey;
                return line;
            }

            /** @brief 부지 하나 — 바닥 높이의 칸 선, 경계, 원점 위의 `id  X x Z` 라벨입니다. */
            static void gatherPlot( const HousingPlotComponent& plot, EditorVisualizerDrawList& outDrawList )
            {
                float3  origin   = {};
                float32 cellSize = 0.0f;
                if ( plot.tryGetPlotGrid( origin, cellSize ) == false )
                    return; // 루트 · 카탈로그가 없는 부지는 맵 검사가 알린다
                const HousingPlotDesc& settings = plot.getSettings();
                const float32          sizeX    = static_cast<float32>( settings._sizeX ) * cellSize;
                const float32          sizeZ    = static_cast<float32>( settings._sizeZ ) * cellSize;
                if ( settings._sizeX <= kMaxGridCells && settings._sizeZ <= kMaxGridCells )
                {
                    for ( int32 x = 1; x < settings._sizeX; ++x )
                    {
                        const float32 offset = static_cast<float32>( x ) * cellSize;
                        outDrawList.addLine( makeLine( origin + float3{ offset, 0.0f, 0.0f }, origin + float3{ offset, 0.0f, sizeZ }, SW_THEME_COLOR_KEY( "Viewport", "HousingCell" ), kCellThickness ) );
                    }
                    for ( int32 z = 1; z < settings._sizeZ; ++z )
                    {
                        const float32 offset = static_cast<float32>( z ) * cellSize;
                        outDrawList.addLine( makeLine( origin + float3{ 0.0f, 0.0f, offset }, origin + float3{ sizeX, 0.0f, offset }, SW_THEME_COLOR_KEY( "Viewport", "HousingCell" ), kCellThickness ) );
                    }
                }
                const float3 arrCorner[] = {
                    origin, origin + float3{sizeX, 0.0f,  0.0f},
                    origin + float3{sizeX, 0.0f, sizeZ},
                    origin + float3{ 0.0f, 0.0f, sizeZ}
                };
                outDrawList.addLoop( arrCorner, 4, makeLine( origin, origin, SW_THEME_COLOR_KEY( "Viewport", "HousingPlot" ), kBoundsThickness ) );
                StringBuilder<constant::buffer::kMax256> labelBuilder;
                labelBuilder.appendFormat( "%#  %# x %#", settings._plotID.c_str(), settings._sizeX, settings._sizeZ );
                EditorVisualizerDrawList::Text label{};
                label._position  = origin;
                label._text      = labelBuilder.toString();
                label._colorRole = EditorVisualizerColorRole::ThemeToken;
                label._themeKey  = SW_THEME_COLOR_KEY( "Viewport", "Label" );
                label._bShadow   = false;
                outDrawList._listText.push_back( label );
            }

            /** @brief 활성 씬의 부지를 모두 모읍니다. 색은 테마 토큰 `Viewport.HousingPlot` · `Viewport.HousingCell` · `Viewport.Label` 입니다. */
            static void gatherPlots( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                if ( args._pObjectManager == nullptr )
                    return;
                for ( const HousingPlotComponent* pPlot : args._pObjectManager->getComponentRegistry().getAll<HousingPlotComponent>() )
                {
                    gatherPlot( *pPlot, outDrawList );
                }
            }

            /** @brief 감시 값 `Editor.HousingPlotFrames` 입니다. 활성 씬에서 틀(원점 · 칸 크기)을 읽어 그릴 수 있는 부지 수 — 플레이 전 에디터에서 카탈로그를 얻는 길을 본다. */
            [[nodiscard]] static bool readPlotFrames( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                uint32 count = 0;
                for ( const HousingPlotComponent* pPlot : pManager->getComponentRegistry().getAll<HousingPlotComponent>() )
                {
                    float3  origin   = {};
                    float32 cellSize = 0.0f;
                    count += pPlot->tryGetPlotGrid( origin, cellSize ) ? 1 : 0;
                }
                outValue = static_cast<float64>( count );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorHousingPlotFrames, "Editor.HousingPlotFrames", "Housing plots in the active scene whose bounds the viewport can draw", &HousingPlotVisualizerInternal::readPlotFrames, DrawnFrame );

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, HousingPlot, { "housing.plot", 910 }, SW_EDITOR_ICON_NAME( "Grid" ), true, SW_LOCKEYREF( "EdPluginVisualizer", "HousingPlotLabel" ),
                        SW_LOCKEYREF( "EdPluginVisualizer", "HousingPlotTip" ), &HousingPlotVisualizerInternal::gatherPlots );
} // namespace sw::editor
