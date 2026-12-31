/**
 * @file ClothComponent.h
 * @brief 천 — 사각 격자 소프트 바디(Jolt `SoftBody`)를 오브젝트 자리에 걸고, 고정한 가장자리가 오브젝트를 따라 움직입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshVertex;
    struct PhysicsSoftBodyDesc;
    struct PhysicsSoftBodySkinnedVertex;

    class Mesh;
    class MeshComponent;
    class SkeletalMeshComponent;

    /** @brief 천 격자의 어느 정점을 오브젝트에 고정하는가입니다. */
    ENUM()
    enum class ClothPinMode : uint8
    {
        None = 0,   ///< 고정하지 않는다(떨어지는 천)
        TopEdge,    ///< 윗변 전체(커튼 · 망토)
        TopCorners, ///< 윗변 양 끝(깃발 · 해먹)
    };

    /**
     * @class ClothComponent
     * @brief 물리 천입니다(유니티 `Cloth` · 언리얼 Chaos Cloth 의 자리). 오브젝트 로컬의 XY 평면에 폭 × 높이 격자를 걸고(윗변이 오브젝트 자리,
     *        아래로 −Y), 고정 정점(`_pinMode`)은 프레임마다 오브젝트의 월드 자세를 따르며 나머지는 중력 · 충돌 · 구속으로 움직입니다.
     *        `_listPinBone` 을 정하면 이 오브젝트나 조상의 스켈레탈 메시 뼈를 따릅니다 — 하나면 그 뼈를 단단히, 둘 이상이면 윗변을 왼쪽부터 그 뼈들에
     *        나눠 가중한 스킨 구속(Jolt `Skinned`, 최대 거리 0)으로(망토: 왼 어깨 · 등 · 오른 어깨).
     * @details 시작한 뒤 첫 물리 프레임에 소프트 바디를 만들고, 값이 바뀌거나 순간이동하면 다시 만듭니다. 정점 위치(`getVertices`)는 물리 프레임 끝의
     *          월드 위치이고 격자 순서(행 우선, 윗줄부터)입니다. 오브젝트 배율은 쓰지 않습니다(크기는 `_width` · `_height`). 2D 물리에는 없습니다.
     *
     *          모양: `_wrapDegree` 로 Y 축을 두르면 치마가 되고, `_bottomWidthScale` 이 밑단을 넓히고, `_waveCount` · `_waveDepth` 가 밑단에 물결(프릴)을 넣는다. 쉬는 격자의 변 길이 · 꺾임이 곧 구속의 목표라 프릴은 움직이는 동안에도 남는다.
     *          두른 천의 양 끝 열은 잇지 않는다(뒤트임).
     *
     *          그리기: 같은 오브젝트에 `MeshComponent` 가 있으면 동적 메시 하나를 만들어 걸고 물리 프레임마다 격자 위치만 갱신한다(`Mesh::setDynamicPositions` — 정점으로 펴기 · 노멀은 모프 컴퓨트가 한다).
     *          정점은 격자마다 앞 · 뒷면 하나씩이고 인덱스는 만들 때 한 번 준다(`makeFirstVertices` · `makeRenderIndices` — 노멀은 격자 이웃 면의 합, UV 는 격자 0..1, 정점 색 1). 머티리얼은 그 메시 컴포넌트가 정한다.
     *          격자 크기가 바뀌거나 다른 쪽이 메시를 갈아 끼우면 새로 만든다. 메시 컴포넌트가 없으면 그리지 않는다(물리만 — 물리 디버그 그리기로 보인다).
     * @note 프레임마다 격자 위치 열 × 행 개를 같은 구간에 덮어 올린다(기본 11 × 11 은 121 개, 개당 16 B).
     *
     *          LOD: 조상 스켈레탈 메시의 애니메이션 LOD 등급(`AnimationLODState::_lodGrade` — 그래프 · 리그 노드의 `max_lod` 와 같은 한 축)으로 반복 수를 낮추고
     *          (`_listLODIterationCount`), `_maxLOD` 를 넘으면 천을 내린다. 내린 동안은 고정 자세에 걸린 쉬는 격자(`makeRestVertices`)를 그린다 — 언리얼 Chaos Cloth 가
     *          시뮬레이션을 끈 LOD 에서 스킨 메시를 그리는 것과 같은 자리다(그쪽은 LOD 마다 시뮬레이션 메시를 따로 두고, 반복 수는 LOD 와 따로다 — 기억에 의존한 비교).
     *          여기서는 격자가 하나라 LOD 는 반복 수와 켜고 끄기만 바꾼다. 다시 켜면 지금 고정 자세에서 새로 만든다(스킨이면 그 프레임에 스킨 위치에 바로 둔다) —
     *          옛 정점에서 이어 가면 내린 동안 옮겨 간 고정점이 천을 잡아채 튄다. 스켈레탈 메시 조상이 없는 천은 등급 0 이다.
     */
    REFLECT( Category = "Physics", DisplayName = "Cloth", Tooltip = "Grid soft body hanging from this object; pinned vertices follow the transform", Meta = "Icon=Physics" )
    class SW_API ClothComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit ClothComponent( GameObject& owner );
        ~ClothComponent() override = default;

        /** @brief 마지막 물리 프레임의 정점 월드 위치입니다(격자 순서 — 행 우선, 윗줄부터). 천이 없으면 비어 있습니다. */
        const vector<float3>& getVertices() const { return _listVertex; }
        /** @brief 가로 정점 수입니다. */
        uint32 getColumnCount() const { return _columnCount; }
        /** @brief 바람 항력 계수입니다. 0 이면 바람을 받지 않습니다(다음 고정 스텝부터). */
        void setWindDrag( float32 windDrag ) { _windDrag = windDrag; }
        /** @brief 고정 방식을 바꿉니다. 다음 물리 프레임에 천을 다시 만듭니다. */
        void setPinMode( ClothPinMode pinMode );
        /** @brief 충돌 프로필 이름(물리 설정 표의 이름)을 바꿉니다. 다음 물리 프레임에 천을 다시 만듭니다. */
        void setLayer( const hashed_string& layer );

        /** @brief LOD 를 정합니다(`_maxLOD` · `_listLODIterationCount`, 클래스 설명의 LOD). 다음 물리 프레임부터 따릅니다. */
        void setLOD( int32 maxLOD, const vector<uint32>& listLODIterationCount );
        /** @brief 조상 스켈레탈 메시의 LOD 등급입니다. 스켈레탈 메시 조상이 없으면 0 입니다. */
        FUNCTION( Watch = "Cloth.LODGrade", Tooltip = "Animation LOD grade the first cloth reads from its ancestor skeletal mesh" )
        uint8 readLODGrade() const;

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        /** @brief 씬의 바람과 힘장(`ForceFieldSubsystem`)을 이번 고정 스텝만큼 천에 겁니다. 바람 컴포넌트가 없는 씬은 바람이 없다. */
        void onPrePhysicsStep( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;

    public:
        /// @brief 솔버 반복 수의 범위입니다. 솔버는 0 반복을 받지 않아 범위 밖은 자르고(`computeLODIterationCount`) 데이터 검증(DevTools `ClothDataValidators.cpp`)이 알린다.
        static constexpr uint32 kMinIterationCount = 1;
        static constexpr uint32 kMaxIterationCount = 32;

    private:
        /** @brief 천 하나의 이번 메시 갱신입니다 — 게임 스레드가 준비하고, 병렬 본문이 짓고, 게임 스레드가 메시 컴포넌트에 겁니다. */
        struct RenderUpdate
        {
            ClothComponent*  _pCloth{ nullptr };
            MeshComponent*   _pMesh{ nullptr };   ///< 그릴 메시 컴포넌트. 없으면 널이고 정점만 읽는다
            shared_ptr<Mesh> _newMesh{};          ///< 새로 지을 메시. 비어 있으면 `_renderMesh` 의 위치만 바꾼다
            float4x4         _worldToLocal{};     ///< 격자 위치(월드) → 메시 공간
            uint8            _bBuilt{ SW_FALSE }; ///< 메시가 정점을 받았다
        };

        /** @brief 프레임 끝의 고정 스텝 훅입니다(`FixedStepBatchFunction`) — 천마다 준비하고(게임 스레드), 정점 읽기와 메시 갱신을 천끼리 나눠 돌리고, 메시 컴포넌트에는 차례로 겁니다. */
        static void runFrameEndBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count );
        /** @brief 게임 스레드 — 메시 컴포넌트를 찾고 새로 지어야 하면 메시를 만들어 둡니다. 정점은 보지 않는다(아직 읽기 전이다). */
        RenderUpdate prepareRenderUpdate();
        /** @brief 이번 정점을 동적 메시에 넣습니다. 새 메시면 첫 기하를 짓고, 이미 있는 메시면 달라진 격자 위치만 넣습니다. 병렬 본문에서 돈다 — 이 천의 값만 읽고 이 천의 메시와 @p inoutUpdate 만 쓴다. */
        void buildRenderMesh( RenderUpdate& inoutUpdate ) const;
        /** @brief 게임 스레드 — 지은 메시를 메시 컴포넌트에 겁니다. */
        void commitRenderUpdate( const RenderUpdate& update );
        /** @brief 이 오브젝트부터 조상으로 올라가 처음 만난 스켈레탈 메시입니다(본 · LOD 등급을 읽는다). 없으면 nullptr 입니다. */
        const SkeletalMeshComponent* findSkeletalMesh() const;
        /** @brief 이 오브젝트부터 조상으로 올라가 처음 만난 스켈레탈 메시의 본 @p boneName 의 월드 행렬입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGetBoneWorld( const hashed_string& boneName, float4x4& outBoneWorld ) const;
        /** @brief 이번 등급의 반복 수를 소프트 바디에 줍니다(바뀐 때만). */
        void applyLODIterationCount( ScenePhysicsSubsystem& physics, uint8 lodGrade );
        /** @brief `_listPinBone` 순서대로 본 월드 행렬을 채웁니다. 하나라도 없으면 false 입니다. */
        [[nodiscard]] bool tryGetPinBoneWorlds( vector<float4x4>& outListBoneWorld ) const;
        /** @brief 스킨 구속에 이번 뼈 자세를 줍니다. @p bHardSkinAll 이면 스킨 위치에 바로 둡니다(만든 프레임). */
        void applySkinningPose( ScenePhysicsSubsystem& physics, bool bHardSkinAll );
        /** @brief 이번 정점을 메시 공간으로 옮긴 값이 마지막에 메시에 넣은 위치와 모두 같은지입니다. `_renderMesh` 가 있을 때만 부릅니다. */
        bool isRenderPositionCurrent( const float4x4& worldToLocal ) const;
        /** @brief 같은 오브젝트의 `MeshComponent` 에 건 동적 메시(`_renderMesh`)의 정점을 이번 값으로 바꿉니다(없으면 만들어 겁니다). 메시 컴포넌트나 정점이 없거나 정점이 그대로면 아무것도 하지 않습니다. */
        FUNCTION( TestCallable )
        void updateRenderMesh();

        /**
         * @brief 이 컴포넌트의 값으로 만든 소프트 바디 서술자입니다(테스트 · 도구가 본다).
         * @param position @p rotation 천을 걸 월드 자세(윗변 가운데)입니다.
         */
        PhysicsSoftBodyDesc makeSoftBodyDesc( const float3& position, const quaternion& rotation, uint8 layer ) const;
        /**
         * @brief 새 메시의 첫 기하입니다 — 격자 정점(`_listVertex`)을 메시 공간으로 옮긴 앞면 격자 뒤에 노멀이 반대인 뒷면 격자가 이어진다. UV 는 격자 0..1 이다.
         *        탄젠트(손잡이 · 이음매 표시)도 채운다 — 비워 두면 `Mesh::setDynamicVertices` 가 정렬부터 구한다.
         */
        vector<MeshVertex> makeFirstVertices( const float4x4& worldToLocal ) const;
        /**
         * @brief 그리는 정점(`makeFirstVertices`)을 잇는 삼각형 인덱스입니다.
         * @details 앞면은 격자 삼각형의 감김(윗줄이 위인 정면에서 +Z), 뒷면은 감김을 뒤집는다 — 이 엔진의 앞면 규약(바깥을 향한 감김)이다.
         */
        vector<uint32> makeRenderIndices() const;
        /** @brief 격자 정점 (@p row, @p column) 의 쉬는 자리입니다(서술자 로컬 — 평면은 윗변 가운데, 두른 천은 축의 위 끝이 원점, 아래로 −Y). 두름 · 밑단 폭 · 프릴이 여기서만 들어간다. 정점 순서는 행 우선이다. */
        float3 computeGridVertex( uint32 row, uint32 column ) const;

        /** @brief 격자 칸마다 @p function( topLeft, bottomLeft, topRight, bottomRight ) 를 정점 번호로 부릅니다. 칸의 두 삼각형은 (tl, bl, tr) · (tr, bl, br) 이다. */
        template <typename TFunction>
        void forEachGridCell( TFunction&& function ) const;

        /**
         * @brief 천 몸이 서는 월드 자세입니다. 본이 하나면 그 본(고정 정점이 본을 단단히 따른다), 없거나 둘 이상이면 오브젝트 자세입니다.
         * @return 정한 본 가운데 스켈레탈 메시나 본이 없는 것이 있으면 false 입니다(천을 만들지 않는다 — 오브젝트 자세로 대신하지 않는다).
         */
        [[nodiscard]] bool tryGetPinPose( float3& outPosition, quaternion& outRotation ) const;
        /** @brief 본이 둘 이상이고 고정 정점이 있으면 true 입니다 — 고정 정점이 뼈 가중 스킨 구속(Jolt `Skinned`)이 됩니다. */
        bool isSkinnedPin() const;
        /** @brief 윗변 열 @p column 의 고정 정점이 따를 뼈 가중입니다(뼈 i 는 열 비율 i / (뼈 수 - 1) 자리, 이웃한 두 뼈 사이를 선형으로). 본이 둘 이상일 때만 뜻이 있습니다. */
        void computePinSkinWeights( uint32 column, PhysicsSoftBodySkinnedVertex& outSkinned ) const;
        /** @brief LOD 등급 @p lodGrade 에서 천을 시뮬레이션하는지입니다(`_maxLOD` 가 음수면 모든 등급). */
        FUNCTION( TestCallable )
        bool isSimulatedAtLOD( uint8 lodGrade ) const { return _maxLOD < 0 || static_cast<int32>( lodGrade ) <= _maxLOD; }
        /** @brief LOD 등급 @p lodGrade 의 반복 수입니다. 등급 0 은 `_iterationCount`, 등급 g 는 `_listLODIterationCount[g - 1]`(목록 끝을 넘으면 마지막 값)이고 1..32 로 자릅니다. */
        FUNCTION( TestCallable )
        uint32 computeLODIterationCount( uint8 lodGrade ) const;
        /** @brief 천을 내린 LOD 에서 쓰는 정점입니다 — 격자의 쉬는 자세(`makeSoftBodyDesc` 의 정점)를 월드 자세 @p position · @p rotation 으로 옮긴 것(`getVertices` 순서)입니다. */
        FUNCTION( TestCallable )
        void makeRestVertices( const float3& position, const quaternion& rotation, vector<float3>& outListVertex ) const;

    private:
        PROPERTY( Category = "Cloth", Min = 0.01, Tooltip = "Width along the local X axis", Units = m )
        float32 _width{ 1.0f };
        PROPERTY( Category = "Cloth", Min = 0.01, Tooltip = "Height hanging down the local -Y axis", Units = m )
        float32 _height{ 1.0f };
        PROPERTY( Category = "Shape", Min = 0.0, Max = 360.0, Tooltip = "Degrees the width wraps around the local Y axis: 0 is a flat sheet, 360 a skirt (the width is the waist length, the open seam is at the back)" )
        float32 _wrapDegree{ 0.0f };
        PROPERTY( Category = "Shape", Min = 0.01, Tooltip = "Front to back radius of a wrapped cloth as a multiple of its side radius (a waist is flatter than a circle)" )
        float32 _wrapDepthScale{ 1.0f };
        PROPERTY( Category = "Shape", Min = 0.01, Tooltip = "Hem width as a multiple of the top width (above 1 flares)" )
        float32 _bottomWidthScale{ 1.0f };
        PROPERTY( Category = "Shape", Min = 0, Max = 32, Tooltip = "Frill waves along the hem; use at least four columns per wave" )
        uint32 _waveCount{ 0 };
        PROPERTY( Category = "Shape", Min = 0.0, Tooltip = "How far the frills swing out at the hem (none at the top edge)", Units = m )
        float32 _waveDepth{ 0.0f };
        PROPERTY( Category = "Cloth", Min = 2, Max = 64, Tooltip = "Vertices along the width" )
        uint32 _columnCount{ 11 };
        PROPERTY( Category = "Cloth", Min = 2, Max = 64, Tooltip = "Vertices along the height" )
        uint32 _rowCount{ 11 };
        PROPERTY( Category = "Cloth", Tooltip = "Skeletal mesh bones the pinned vertices follow: none follows the object, one follows that bone rigidly, two or more skin the top edge across them (left to right)" )
        vector<hashed_string> _listPinBone{};
        PROPERTY( Category = "Cloth", Tooltip = "Which vertices follow this object" )
        ClothPinMode _pinMode{ ClothPinMode::TopEdge };
        PROPERTY( Category = "Cloth", Min = 0.001, Tooltip = "Total mass of the free vertices", Units = kg )
        float32 _mass{ 1.0f };
        PROPERTY( Category = "Stiffness", Min = 0.0, Tooltip = "Edge stretch compliance (inverse stiffness); 0 does not stretch" )
        float32 _stretchCompliance{ 0.0f };
        PROPERTY( Category = "Stiffness", Min = 0.0, Tooltip = "Diagonal shear compliance" )
        float32 _shearCompliance{ 0.0f };
        PROPERTY( Category = "Stiffness", Min = 0.0, Tooltip = "Bend compliance between neighbouring triangles; larger folds more easily" )
        float32 _bendCompliance{ 1.0e-3f };
        PROPERTY( Category = "Simulation", Min = 0.0, Tooltip = "Linear velocity damping" )
        float32 _linearDamping{ 0.1f };
        PROPERTY( Category = "Simulation", Min = 0.0, Tooltip = "Friction against other bodies" )
        float32 _friction{ 0.2f };
        PROPERTY( Category = "Simulation", Tooltip = "Multiplier on scene gravity" )
        float32 _gravityFactor{ 1.0f };
        PROPERTY( Category = "Simulation", Min = 0.0, Tooltip = "Collision radius of each vertex", Units = m, Meta = "Shape=None" )
        float32 _vertexRadius{ 0.01f };
        PROPERTY( Category = "Simulation", Min = 1, Max = 32, Tooltip = "Constraint solver iterations per step" )
        uint32 _iterationCount{ 5 };
        PROPERTY( Category = "Simulation", Min = 0.0, Tooltip = "Air drag coefficient of the scene wind on each face; 0 ignores the wind (indoor cloth)" )
        float32 _windDrag{ 1.0f };
        PROPERTY( Required, Category = "Simulation", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{};
        PROPERTY( Category = "LOD", Tooltip = "Highest animation LOD grade of the ancestor skeletal mesh that still simulates the cloth (-1: every grade). Above it the cloth shows its rest grid" )
        int32 _maxLOD{ constant::InvalidIndex::kInt32 };
        PROPERTY( Category = "LOD", Tooltip = "Solver iterations from LOD grade 1 upward (grade 0 uses Iteration Count; past the end the last entry holds; empty: Iteration Count at every grade)" )
        vector<uint32> _listLODIterationCount{};

        PROPERTY( NoSave )
        vector<float3> _listVertex; ///< 마지막 물리 프레임 끝의 정점 월드 위치(게임 스레드와 프레임 끝의 병렬 본문이 쓴다). LOD 로 내린 동안은 쉬는 격자다
        PROPERTY( NoSave )
        vector<float4x4> _listPinBoneWorld; ///< 스킨 고정이 프레임마다 넘기는 뼈 월드 행렬(`applySkinningPose` 의 임시 — 할당을 재사용한다)
        PROPERTY( NoSave )
        shared_ptr<Mesh> _renderMesh; ///< 메시 컴포넌트에 건 동적 메시(`updateRenderMesh`)
        PROPERTY( NoSave )
        uint32 _renderColumnCount; ///< `_renderMesh` 의 인덱스를 만든 열 수
        PROPERTY( NoSave )
        PhysicsSoftBodyHandle _softBody;
        // 지금 소프트 바디에 준 반복 수다(천이 없으면 0). 감시 값만 읽어 getter 없이 올린다.
        PROPERTY( NoSave, ReadOnly, Watch = "Cloth.IterationCount", Tooltip = "Solver iterations given to the first cloth's soft body (0: no soft body, e.g. suspended by LOD)" )
        uint32 _appliedIterationCount{ 0 };
        PROPERTY( NoSave )
        uint8 _bPinBoneErrorReported : 1; ///< 고정 본 없음 오류를 이미 냈다(본이 다시 다 있으면 내린다)
        PROPERTY( NoSave )
        uint8 _bSkeletalMeshErrorReported : 1; ///< 스켈레탈 메시 덮어쓰기 오류를 이미 냈다(메시 컴포넌트가 바뀌면 내린다)
        PROPERTY( NoSave, ReadOnly, Watch = "Cloth.LODSuspended", Tooltip = "1 while the first cloth is suspended by its LOD (_maxLOD) and shows its rest grid" )
        uint8                  _bLODSuspended : 1; ///< LOD 등급이 `_maxLOD` 를 넘어 천을 내렸다(쉬는 격자를 그린다)
        [[maybe_unused]] uint8 _reserved      : 5;
    };
} // namespace sw
