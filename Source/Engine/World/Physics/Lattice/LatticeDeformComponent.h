/**
 * @file LatticeDeformComponent.h
 * @brief 같은 오브젝트의 메시를 격자(FFD)로 눌렀다 튕기게 합니다 — 힘장 · 충격, 맞음, 곡선이 제어점을 움직입니다.
 * @details 언리얼 Lattice Deformer · 유니티 Lattice 자리. 메시를 복사해 GPU 변형 프로그램을 걸고(`Mesh::setGPUDeformProgram`), CPU 는 제어점의 감쇠 용수철만
 *          셉니다. 그림에만 쓰는 값이라 판정 · 충돌 · 저장에 들어가지 않습니다. 스킨 · 구간 여럿인 메시는 받지 않고, LOD 는 LOD 0 만 그립니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Mesh;
    class MeshComponent;
    struct LatticeDeformMeshBuild;

    /** @class LatticeDeformComponent @brief 격자 변형입니다. 파일 머리말 참고. */
    REFLECT( Category = "Rendering 3D", DisplayName = "Lattice Deform", Tooltip = "Squashes and wobbles the mesh of this object by a lattice driven by force fields, hits and a curve" )
    class SW_API LatticeDeformComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LatticeDeformComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit LatticeDeformComponent( GameObject& owner );
        ~LatticeDeformComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief @p sourcePosition 쪽에서 맞은 것으로 눌러 찌그리고 곡선을 처음부터 다시 틉니다. */
        void applyHit( const float3& sourcePosition );

    private:
        int32 getCountX() const;
        int32 getCountY() const;
        int32 getCountZ() const;
        /** @brief 메시 컴포넌트가 지금 변형용 메시를 그리면 true 입니다. */
        bool isAttached( const MeshComponent& meshComponent ) const;
        /** @brief 원본 메시를 복사한 GPU 변형용 메시로 바꿔 끼웁니다. 복사는 워커가 하고(`startMeshBuild`), 아직 읽거나 짓는 중이거나 받지 않는 메시면 false 입니다. */
        [[nodiscard]] bool attachMesh( MeshComponent& meshComponent );
        /** @brief @p source 의 변형용 메시를 워커에서 짓게 합니다. 결정적 실행이면 그 자리에서 짓습니다. */
        void startMeshBuild( const shared_ptr<Mesh>& source );
        /** @brief 힘장에서 제어점마다의 가속을 구합니다. 미는 힘이 하나도 없으면 false 입니다(목록은 비었거나 모두 0). */
        [[nodiscard]] bool collectAcceleration( vector<float3>& outListAcceleration ) const;
        /** @brief 지금 제어점으로 프로그램을 다시 겁니다(틱 뒤 게임 스레드). */
        void uploadProgram();
        /** @brief 월드 @p center 에서 @p radius 안의 제어점에 월드 속도 @p velocity 를 거리에 비례해 줄여 더합니다. */
        void applyImpulse( const float3& center, float32 radius, const float3& velocity );
        /** @brief 누름 곡선을 처음부터 다시 틉니다. 키가 없으면 아무것도 하지 않습니다. */
        void playSquash();
        /** @brief 용수철 · 곡선을 @p deltaSeconds 만큼 보냅니다. @p listAcceleration 은 제어점마다의 바깥 가속(상자 비율/s²)이며 비면 0 입니다. */
        FUNCTION( TestCallable )
        void step( float32 deltaSeconds, const vector<float3>& listAcceleration );
        /** @brief 지금 제어점(정규 좌표) — 항등 격자 + 용수철 변위 + 곡선 누름입니다. */
        FUNCTION( TestCallable )
        void rebuildControlPoints( vector<float3>& outListPoint ) const;
        /** @brief 해상도에 맞춰 변위 · 속도를 0 으로 둡니다. */
        FUNCTION( TestCallable )
        void resetLattice();
        /** @brief 지금 가장 크게 움직인 제어점의 용수철 변위(상자 비율)입니다. */
        FUNCTION( TestCallable )
        float32 computeMaxOffset() const;
        /** @brief 용수철과 곡선이 모두 멎었으면 true 입니다. */
        FUNCTION( TestCallable )
        bool isAtRest() const { return _bAtRest != SW_FALSE; }
        /** @brief 월드 벡터를 메시 로컬을 거쳐 상자 비율로 바꿉니다(회전 · 비균등 배율 반영, 두께 0 인 축은 0). */
        FUNCTION( TestCallable )
        static float3 toBoxRatio( const float3& worldVector, const float4x4& world, const float3& boxSize );
        /** @brief 걸 변형 프로그램을 만듭니다(상자 @p box 는 메시 로컬). */
        FUNCTION( TestCallable )
        static void rebuildProgram( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint, vector<float4>& outListProgram );

    private:
        PROPERTY( Category = "Lattice", DisplayName = "Resolution X", Min = 2, Max = 8, Tooltip = "Control points along X" )
        uint32 _resolutionX{ 3 };
        PROPERTY( Category = "Lattice", DisplayName = "Resolution Y", Min = 2, Max = 8, Tooltip = "Control points along Y" )
        uint32 _resolutionY{ 3 };
        PROPERTY( Category = "Lattice", DisplayName = "Resolution Z", Min = 2, Max = 8, Tooltip = "Control points along Z" )
        uint32 _resolutionZ{ 3 };
        PROPERTY( Category = "Spring", DisplayName = "Stiffness", Min = 0.0, Tooltip = "How hard a control point pulls back to rest" )
        float32 _stiffness{ 60.0f };
        PROPERTY( Category = "Spring", DisplayName = "Damping", Min = 0.0, Tooltip = "How fast the wobble dies" )
        float32 _damping{ 6.0f };
        PROPERTY( Category = "Spring", DisplayName = "Max Offset", Min = 0.0, Max = 1.0, Tooltip = "Largest control point move as a ratio of the mesh box" )
        float32 _maxOffset{ 0.35f };
        PROPERTY( Category = "Drivers", DisplayName = "Force Field Response", Min = 0.0, Tooltip = "Control point acceleration per unit of force field air velocity" )
        float32 _fieldResponse{ 8.0f };
        PROPERTY( Category = "Drivers", DisplayName = "Hit Speed", Min = 0.0, Tooltip = "World speed a hit pushes the facing control points with", Units = "m/s" )
        float32 _hitSpeed{ 4.0f };
        PROPERTY( Category = "Drivers", DisplayName = "Squash Curve", Tooltip = "Time s -> height squash ratio; the top moves down and the sides bulge" )
        FloatCurve _squashCurve{};
        PROPERTY( Category = "Drivers", DisplayName = "Loop Squash", Tooltip = "Replay the squash curve from the start when it ends" )
        uint8 _bLoopSquash : 1;
        PROPERTY( Category = "Spring", DisplayName = "Anchor Base", Tooltip = "Keep the lowest control layer still" )
        uint8 _bAnchorBase : 1;
        PROPERTY( NoSave )
        uint8 _bSquashPlaying : 1;
        PROPERTY( NoSave )
        uint8 _bAtRest : 1;
        PROPERTY( NoSave )
        uint8                  _bRejected : 1; ///< 받지 않는 메시라 오류를 한 번 남겼다
        [[maybe_unused]] uint8 _reserved  : 3;
        PROPERTY( NoSave )
        float32 _squashTime{ 0.0f };
        PROPERTY( NoSave )
        vector<float3> _listOffset;
        PROPERTY( NoSave )
        vector<float3> _listVelocity;
        PROPERTY( NoSave )
        vector<float3> _listAcceleration; ///< 이번 틱의 제어점 가속(할당을 틱마다 다시 쓴다)
        PROPERTY( NoSave )
        shared_ptr<Mesh> _sourceMesh;
        PROPERTY( NoSave )
        shared_ptr<Mesh> _deformMesh;
        PROPERTY( NoSave )
        shared_ptr<LatticeDeformMeshBuild> _meshBuild; ///< 짓는 중이거나 걸기를 기다리는 변형용 메시
        PROPERTY( NoSave, ReadOnly, Tooltip = "Largest control point offset seen so far" )
        float32 _peakOffset{ 0.0f };
        PROPERTY( NoSave )
        float32 _sourceBoundsRadius{ 0.0f };
        PROPERTY( NoSave )
        float3 _boxMin{};
        PROPERTY( NoSave )
        float3 _boxMax{};
    };
} // namespace sw
