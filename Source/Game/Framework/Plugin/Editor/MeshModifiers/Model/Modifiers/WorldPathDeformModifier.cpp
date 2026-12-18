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

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 월드 경로 따라 휘기입니다. */
    class WorldPathDeformModifier final : public PathFollowModifier
    {
    public:
        WorldPathDeformModifier()
            : PathFollowModifier( PathModifierUtil::PathSpace::World, "Spline object the mesh follows, read in world space" )
            , _stretchParam{
                  addParam( MeshModifierParamDef{ "Stretch", MeshModifierParamKind::Float, kStretchRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Path", "Scale of the mesh length along the path" ) )
        },
            _distanceParam{ addParam( MeshModifierParamDef{ "Distance", MeshModifierParamKind::Float, kSignedDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Slide the mesh along the path by a distance", "m" ) ) },
            _rotateParam{ addParam( MeshModifierParamDef{ "Rotate", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Roll of the mesh around the path", "deg" ) ) },
            _twistParam{ addParam( MeshModifierParamDef{ "Twist", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Extra roll added along the path", "deg" ) ) },
            _loopParam{ addParam( MeshModifierParamDef{ "Loop", MeshModifierParamKind::Bool, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Wrap around when the mesh runs past the path ends" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Moves the mesh onto a spline placed in the world and bends it along it."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float32 length = 0.0f;
            if ( tryGetPathLength( context, length ) == false )
                return point._position;
            const uint32                        axis     = context._axisIndex;
            const float32                       height   = MeshModifier::getComponent( point._position, axis ) - MeshModifier::getComponent( context._bounds._min, axis );
            const float32                       distance = shadermath::MeshModifierMath::computePathDistance( height, getFloat( _stretchParam ), getFloat( _distanceParam ), length, true );
            const shadermath::ModifierAxisPoint rolled   = shadermath::MeshModifierMath::applyPathRoll( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _rotateParam ),
                                                                                                        getFloat( _twistParam ), MeshModifier::getAxisFraction( point._position, context ) );
            return placeOnPath( point, context, length, distance, getBool( _loopParam ), rolled._u, rolled._v );
        }

    private:
        uint32 _stretchParam;
        uint32 _distanceParam;
        uint32 _rotateParam;
        uint32 _twistParam;
        uint32 _loopParam;
    };

    SW_MESH_MODIFIER( WorldPathDeformModifier, "worldpathdeform", "World Path Deform", "Path" );
} // namespace sw::editor
