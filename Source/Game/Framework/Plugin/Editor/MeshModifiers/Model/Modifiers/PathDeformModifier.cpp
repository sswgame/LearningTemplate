/**
 * @file PathDeformModifier.cpp
 * @brief 메시를 경로(스플라인) 모양을 따라 휘게 하는 모디파이어입니다. Path Deform 은 경로를 자기 오브젝트 공간 좌표로 읽어 메시가 제자리에서 휘고,
 *        World Path Deform 은 경로 표본을 월드 → 모디파이어 공간으로 옮겨 메시가 월드에 놓인 경로 위로 간다(경로를 움직이면 메시도 따라간다).
 * @details 둘은 경로 공간과 시작 자리 칸(경로 길이에 대한 비율 · 거리 m)만 다른 같은 형식이라 등록 id 만 나눈다.
 *          주축 좌표(상자 아래 끝이 0)를 경로 호 길이로 보고(늘임 배율 · 시작 오프셋 반영), 주축에 수직인 두 성분을 경로 프레임의 단면 좌표로 놓는다.
 *          길이 보존: 늘임 1 이면 주축 거리 = 경로 호 길이다. 경로 참조가 비었거나 표본에 실패하면 항등이다.
 *          매개변수 순서는 Path · Stretch · 시작 자리 · Rotate · Twist · Loop 로 저장된 스택 · GPU 프로그램이 읽는 순서다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathFollowModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/PathModifierUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

namespace sw::editor
{
    /** @brief 경로 따라 휘기입니다. 자기 공간 경로면 시작 자리가 경로 길이에 대한 비율이고, 월드 경로면 거리(m)다. */
    class PathDeformModifier final : public PathFollowModifier
    {
    public:
        explicit PathDeformModifier( PathModifierUtil::PathSpace space = PathModifierUtil::PathSpace::PathLocal )
            : PathFollowModifier( space, space == PathModifierUtil::PathSpace::World ? "Spline object the mesh follows, read in world space"
                                                                                     : "Spline object the mesh follows, read in its own local space" )
            , _stretchParam{
                  addParam( MeshModifierParamDef{ "Stretch", MeshModifierParamKind::Float, kStretchRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Path", "Scale of the mesh length along the path" ) )
        },
            _startParam{ addParam( makeStartParam( space ) ) },
            _rotateParam{ addParam( MeshModifierParamDef{ "Rotate", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Roll of the mesh around the path", "deg" ) ) },
            _twistParam{ addParam( MeshModifierParamDef{ "Twist", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Orientation", "Extra roll added along the path", "deg" ) ) },
            _loopParam{ addParam( MeshModifierParamDef{ "Loop", MeshModifierParamKind::Bool, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Path", "Wrap around when the mesh runs past the path ends" ) ) }
        {
        }

        const utf8* getDescription() const override
        {
            return getPathSpace() == PathModifierUtil::PathSpace::World ? "Moves the mesh onto a spline placed in the world and bends it along it."
                                                                        : "Bends the mesh in place along the shape of a spline.";
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            float32 length = 0.0f;
            if ( tryGetPathLength( context, length ) == false )
                return point._position;
            const uint32                        axis     = context._axisIndex;
            const float32                       height   = MeshModifier::getComponent( point._position, axis ) - MeshModifier::getComponent( context._bounds._min, axis );
            const bool                          bMeters  = getPathSpace() == PathModifierUtil::PathSpace::World;
            const float32                       distance = shadermath::MeshModifierMath::computePathDistance( height, getFloat( _stretchParam ), getFloat( _startParam ), length, bMeters );
            const shadermath::ModifierAxisPoint rolled   = shadermath::MeshModifierMath::applyPathRoll( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _rotateParam ),
                                                                                                        getFloat( _twistParam ), MeshModifier::getAxisFraction( point._position, context ) );
            return placeOnPath( point, context, length, distance, getBool( _loopParam ), rolled._u, rolled._v );
        }

    private:
        static MeshModifierParamDef makeStartParam( PathModifierUtil::PathSpace space )
        {
            if ( space == PathModifierUtil::PathSpace::World )
            {
                return MeshModifierParamDef{
                    "Distance", MeshModifierParamKind::Float, kSignedDistanceRange, float3{ 0.0f, 0.0f, 0.0f }
                }
                    .withLayout( "Path", "Slide the mesh along the path by a distance", "m" );
            }
            return MeshModifierParamDef{
                "Offset",
                MeshModifierParamKind::Float,
                { -1.0f, 1.0f },
                float3{ 0.0f, 0.0f, 0.0f }
            }
                .withLayout( "Path", "Slide the mesh along the path (fraction of path length)" );
        }

    private:
        uint32 _stretchParam;
        uint32 _startParam;
        uint32 _rotateParam;
        uint32 _twistParam;
        uint32 _loopParam;
    };

    namespace
    {
        unique_ptr<MeshModifier> createWorldPathDeform()
        {
            return make_unique<PathDeformModifier>( PathModifierUtil::PathSpace::World );
        }
    } // namespace

    SW_MESH_MODIFIER( PathDeformModifier, "pathdeform", "Path Deform", "Path", SW_MODIFIER_PATHDEFORM );
    SW_MESH_MODIFIER_PRESET( WorldPathDeform, "worldpathdeform", "World Path Deform", "Path", &createWorldPathDeform, SW_MODIFIER_WORLDPATHDEFORM );
} // namespace sw::editor
