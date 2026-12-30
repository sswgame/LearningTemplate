/**
 * @file ParkLayoutVisualizer.cpp
 * @brief 뷰포트 시각화 themepark.layout(툴바 "Park")을 구현합니다. 배치 파일의 놀이기구 영역, 입구, 코스터 트랙을 씬 뷰 도형 값으로 모읍니다(그리기는 `EditorViewportVisualizer::drawAll`).
 */
#include "pch.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/Editor/ParkLayoutPreviewSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct ParkLayoutVisualizerInternal
        {
            /** @brief 놀이기구 이름을 영역 위로 띄우는 높이(m)입니다. */
            static constexpr float32 kLabelLift = 0.5f;

            /** @brief 배치 파일의 선분(놀이기구 영역 · 입구 · 트랙)과 놀이기구 이름을 모읍니다. 이름 색은 테마 토큰 `Viewport.Label` 입니다. */
            static void gather( const EditorViewportVisualizerArgs& /*args*/, EditorVisualizerDrawList& outDrawList )
            {
                ParkLayoutPreviewSubsystem* pPreview = EditorSubsystem::findSubsystem<ParkLayoutPreviewSubsystem>();
                if ( pPreview == nullptr )
                    return;
                (void)pPreview->refresh(); // 바뀌었을 때만 다시 읽는다. 읽기 실패는 refresh 가 알린다
                if ( pPreview->isLoaded() == false )
                    return;
                pPreview->appendSegments( outDrawList );
                for ( const ParkRidePreview& ride : pPreview->getRides() )
                {
                    EditorVisualizerDrawList::Text label{};
                    label._position  = ride._position + float3{ 0.0f, ride._size._y + kLabelLift, 0.0f };
                    label._text      = ride._name;
                    label._colorRole = EditorVisualizerColorRole::ThemeToken;
                    label._themeKey  = SW_THEME_COLOR_KEY( "Viewport", "Label" );
                    label._bShadow   = false;
                    outDrawList._listText.push_back( label );
                }
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, ParkLayout, { "themepark.layout", 900 }, SW_EDITOR_ICON_NAME( "Map" ), false, SW_LOCKEYREF( "EdPluginVisualizer", "ParkLayoutLabel" ),
                        SW_LOCKEYREF( "EdPluginVisualizer", "ParkLayoutTip" ), &ParkLayoutVisualizerInternal::gather );
} // namespace sw::editor
