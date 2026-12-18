/**
 * @file PathDeformModifier.cpp
 * @brief 메시를 경로(스플라인) 모양을 따라 휘게 하는 모디파이어입니다. 경로는 자기 오브젝트 공간 좌표로 읽어 메시는 제자리에서 휜다.
 * @details 주축 좌표(상자 아래 끝이 0)를 경로 호 길이로 보고(늘임 배율 · 시작 오프셋 반영), 주축에 수직인 두 성분을 경로 프레임의 단면 좌표로 놓는다.
 *          길이 보존: 늘임 1 이면 주축 거리 = 경로 호 길이다. 경로 참조가 비었거나 표본에 실패하면 항등이다.
 *          월드에 놓인 경로를 그대로 따라가려면 World Path Deform 을 쓴다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathFollowModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathModifierUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 경로 따라 휘기(경로 자기 공간)입니다. */
    class PathDeformModifier final : public PathFollowModifier
    {
    public:
        PathDeformModifier()
            : PathFollowModifier( PathModifierUtil::PathSpace::PathLocal, "Spline object the mesh follows, read in its own local space" )
            , _stretchParam{
                  addParam( MeshModifierParamDef{ "Stretch", MeshModifierParamKind::Float, kStretchRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Path", "Scale of the mesh length along the path" ) )
        },
            _offsetParam{ addParam( MeshModifierParamDef{ "Offset", MeshModifierParamKind::Float, { -1.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Slide the mesh along the path (fraction of path length)" ) ) },
            _rotateParam{ addParam( MeshModifierParamDef{ "Rotate", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Roll of the mesh around the path", "deg" ) ) },
            _twistParam{ addParam( MeshModifierParamDef{ "Twist", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Extra roll added along the path", "deg" ) ) },
            _loopParam{ addParam( MeshModifierParamDef{ "Loop", MeshModifierParamKind::Bool, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Wrap around when the mesh runs past the path ends" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Bends the mesh in place along the shape of a spline."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float32 length = 0.0f;
            if ( tryGetPathLength( context, length ) == false )
                return point._position;
            const uint32                        axis     = context._axisIndex;
            const float32                       height   = MeshModifier::getComponent( point._position, axis ) - MeshModifier::getComponent( context._bounds._min, axis );
            const float32                       distance = shadermath::MeshModifierMath::computePathDistance( height, getFloat( _stretchParam ), getFloat( _offsetParam ), length, false );
            const shadermath::ModifierAxisPoint rolled   = shadermath::MeshModifierMath::applyPathRoll( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _rotateParam ),
                                                                                                        getFloat( _twistParam ), MeshModifier::getAxisFraction( point._position, context ) );
            return placeOnPath( point, context, length, distance, getBool( _loopParam ), rolled._u, rolled._v );
        }

    private:
        uint32 _stretchParam;
        uint32 _offsetParam;
        uint32 _rotateParam;
        uint32 _twistParam;
        uint32 _loopParam;
    };

    SW_MESH_MODIFIER( PathDeformModifier, "pathdeform", "Path Deform", "Path" );
} // namespace sw::editor
