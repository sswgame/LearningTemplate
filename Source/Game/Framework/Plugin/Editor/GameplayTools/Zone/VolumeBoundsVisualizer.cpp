/**
 * @file VolumeBoundsVisualizer.cpp
 * @brief 뷰포트 시각화 gameplay.volumes(툴바 "Volumes")를 구현합니다. 씬의 지역 · 후처리 · 리버브 볼륨의 월드 경계 상자를 씬 뷰 선 값으로 모읍니다.
 * @details 상자는 셀 나누기가 묻는 것(`tryComputeStreamingBounds`)이라 스트리밍이 보는 크기와 같다(블렌드 반경 · 퍼짐 · 회전 포함, 무한 볼륨은 없다).
 *          모양 그대로의 손잡이는 고른 오브젝트에 `Meta="Shape=..."` 선언이 세운다(`PropertyShapeTool`). 트리거 강체는 물리 모양 시각화가 그린다.
 */
#include "pch.h"

#include "Core/Math/AABB.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Audio/Component/AudioReverbZoneComponent.h"
#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

namespace sw::editor
{
    namespace
    {
        struct VolumeBoundsVisualizerInternal
        {
            static constexpr float32 kBoundsThickness = 1.5f;
            /** @brief 시각화 토글의 툴바 순서입니다(스플라인 920 곁). */
            static constexpr int32 kVisualizerOrder = 930;

            template <typename TVolume>
            static void gatherType( const ComponentRegistry& registry, const EditorVisualizerLine& prototype, EditorVisualizerDrawList& outDrawList )
            {
                for ( const TVolume* pVolume : registry.getAll<TVolume>() )
                {
                    const GameObject& owner        = pVolume->getOwner();
                    const bool        bOwnerActive = owner.isActiveInHierarchy();
                    AABB              bounds{};
                    const bool        bShown = bOwnerActive && pVolume->isActiveInHierarchy();
                    if ( bShown == false || pVolume->tryComputeStreamingBounds( bounds ) == false )
                        continue;
                    outDrawList.addBox( bounds, prototype );
                }
            }

            static void gatherBounds( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                if ( args._pObjectManager == nullptr )
                    return;
                const ComponentRegistry& registry = args._pObjectManager->getComponentRegistry();

                EditorVisualizerLine line{};
                line._thickness = kBoundsThickness;
                line._colorRole = EditorVisualizerColorRole::ThemeToken;
                line._themeKey  = SW_THEME_COLOR_KEY( "Viewport", "Marker" );
                gatherType<ZoneVolumeComponent>( registry, line, outDrawList );
                line._colorRole = EditorVisualizerColorRole::ColliderWire;
                gatherType<PostProcessVolumeComponent>( registry, line, outDrawList );
                gatherType<AudioReverbZoneComponent>( registry, line, outDrawList );
            }
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, Volumes, { "gameplay.volumes", VolumeBoundsVisualizerInternal::kVisualizerOrder }, SW_EDITOR_ICON_NAME( "Cube" ), false,
                        SW_LOCKEYREF( "EdPluginVisualizer", "VolumesLabel" ), SW_LOCKEYREF( "EdPluginVisualizer", "VolumesTip" ), &VolumeBoundsVisualizerInternal::gatherBounds );
} // namespace sw::editor
