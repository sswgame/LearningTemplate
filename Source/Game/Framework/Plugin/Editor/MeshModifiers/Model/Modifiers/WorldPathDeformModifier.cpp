/**
 * @file WorldPathDeformModifier.cpp
 * @brief 메시를 월드에 놓인 경로(스플라인) 위로 옮겨 따라 휘게 하는 모디파이어입니다. 경로 오브젝트의 월드 변환이 그대로 반영됩니다.
 * @details Path Deform 과 같은 사상(주축 좌표 → 호 길이, 수직 성분 → 단면)이되 경로 표본을 월드 → 모디파이어 공간으로 옮겨 쓴다.
 *          그래서 경로를 움직이면 메시도 따라간다. 경로 참조가 비었거나 표본에 실패하면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathFollowModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathModifierUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

namespace sw::editor
{
    /** @brief 월드 경로 따라 휘기입니다. 시작 자리는 거리(m)다. */
    class WorldPathDeformModifier final : public PathBendModifier
    {
    public:
        WorldPathDeformModifier()
            : PathBendModifier( PathModifierUtil::PathSpace::World, "Spline object the mesh follows, read in world space",
                                MeshModifierParamDef{
                                    "Distance", MeshModifierParamKind::Float, kSignedDistanceRange, float3{ 0.0f, 0.0f, 0.0f }
        }
                                    .withLayout( "Path", "Slide the mesh along the path by a distance", "m" ),
                                false )
        {
        }

        const utf8* getDescription() const override { return "Moves the mesh onto a spline placed in the world and bends it along it."; }
    };

    SW_MESH_MODIFIER( WorldPathDeformModifier, "worldpathdeform", "World Path Deform", "Path" );
} // namespace sw::editor
