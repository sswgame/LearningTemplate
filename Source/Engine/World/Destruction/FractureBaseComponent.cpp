#include "pch.h"

#include "Engine/World/Destruction/FractureBaseComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Destruction/DestructionRandom.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Destruction/FractureLeafShapeCacheSubsystem.h"
#include "Engine/World/Destruction/FractureSettings.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    static_assert( FractureBaseComponent::NetworkSync::kMaxDriveTargets == FractureSettings::kMaxPieceCount, "a fracture has at most one group per piece" );

    /** @brief 성능 예산이라 배포본도 바꾼다 — 언리얼 Chaos 의 파괴 예산(`p.Chaos.*` 콘솔 변수)과 같은 자리다. */
    SW_GLOBAL_VARIABLE( int32, gv_fractureShapeWarmMicroseconds, 500, "파괴물이 잎 셰이프를 미리 올리고 쌓인 피해를 적용하는 시간(us, 스레드마다 4 ms 창마다). 0 이하=나누지 않고 그 자리에서 모두" );

    /**
     * @class IFracturePhysics
     * @brief 조각 바디를 3D(Jolt)와 2D(Box2D) 씬에 같은 인터페이스로 만드는 어댑터입니다. 자세는 항상 3D 로 주고받으며, 2D 는 XY 평면과 Z 축 회전을 씁니다.
     */
    class IFracturePhysics
    {
    public:
        IFracturePhysics()                                     = default;
        virtual ~IFracturePhysics()                            = default;
        IFracturePhysics( const IFracturePhysics& )            = delete;
        IFracturePhysics& operator=( const IFracturePhysics& ) = delete;

        /** @brief 이 물리 씬의 잎 셰이프 묶음을 나눠 받습니다. 전에 쥔 묶음은 놓습니다. 셰이프는 미리 짓기나 처음 쓰는 자리(바디 생성)에서 만듭니다. */
        virtual void acquireLeafShapes( FractureLeafShapeCacheSubsystem& table, const shared_ptr<const FractureAsset>& asset, float32 scale, float32 shrink, const hashed_string& material ) = 0;
        /** @brief 잎 셰이프 묶음을 놓습니다. */
        void releaseLeafShapes() { _leafShapes.reset(); }
        /** @brief 쥔 잎 셰이프 묶음입니다. 받기 전이면 nullptr 입니다. */
        FractureLeafShapeCacheSubsystem::Manager* findLeafShapes() const { return _leafShapes.get(); }

        virtual void               createStaticLeafBodies( vector_reference<const uint32> listLeaf, const float3& position, const quaternion& rotation, uint8 layer,
                                                           uint64 userData, vector<PhysicsBodyHandle>& outListBody )       = 0;
        virtual PhysicsBodyHandle  createGroupBody( vector_reference<const uint32> listLeaf, const float3& position, const quaternion& rotation, float32 mass,
                                                    const float3& linearVelocity, const float3& angularVelocity, uint8 layer, uint64 userData,
                                                    PhysicsShapeHandle& outShape )                                         = 0;
        virtual void               destroyBodies( vector_reference<const PhysicsBodyHandle> listBody )                     = 0;
        virtual void               destroyShape( PhysicsShapeHandle shape )                                                = 0;
        [[nodiscard]] virtual bool readPose( PhysicsBodyHandle body, float3& outPosition, quaternion& outRotation ) const  = 0;
        virtual void               readVelocity( PhysicsBodyHandle body, float3& outLinear, float3& outAngular ) const     = 0;
        virtual bool               isSleeping( PhysicsBodyHandle body ) const                                              = 0;
        virtual void               addImpulseAtPoint( PhysicsBodyHandle body, const float3& impulse, const float3& point ) = 0;
        virtual void               setBodyEnabled( PhysicsBodyHandle body, bool bEnabled )                                 = 0;
        /** @brief 바디를 키네마틱으로 바꿉니다. 네트워크가 자세를 정하는 덩어리에 씁니다. */
        virtual void setBodyKinematic( PhysicsBodyHandle body ) = 0;
        /** @brief 키네마틱 바디를 한 스텝 동안 목표 자세로 옮깁니다. 닿는 것은 밀립니다. */
        virtual void moveKinematic( PhysicsBodyHandle body, const float3& position, const quaternion& rotation, float32 deltaTime ) = 0;
        /** @brief 잎 껍질을 그 자세에 놓았을 때 다른 오브젝트(@p ignoreUserData 가 아닌)의 정적 바디에 닿는지 반환합니다(앵커 World). */
        virtual bool overlapsStaticWorld( const FractureAsset& asset, uint32 leaf, float32 scale, const float3& position, const quaternion& rotation,
                                          uint64 ignoreUserData ) const = 0;
        /** @brief 메시 공간 부피(2D 는 넓이)에 곱하는 배율입니다. @p scale 은 오브젝트의 고른 배율입니다. */
        virtual float32 computeVolumeScale( float32 scale ) const = 0;

    protected:
        shared_ptr<FractureLeafShapeCacheSubsystem::Manager> _leafShapes; ///< 같은 에셋의 파괴물과 나눠 쓰는 잎 셰이프
    };

    namespace
    {
        /** @brief 파괴물의 준비(상태 세우기 · 잎 셰이프 미리 짓기)와 쌓인 피해 적용이 이 스레드에서 쓰는 창 예산이다. 파괴물이 모두 나눠 써, 파괴물이 많아도 한 창에 예산만큼만 쓴다. */
        thread_local WindowedTimeBudget t_leafWarmBudget;

        struct FractureBaseComponentInternal
        {
            static constexpr float32 kAxisCount3D           = 3.0f;  ///< 세 축 배율의 평균
            static constexpr float32 kLeafHullInset         = 0.01f; ///< 잎 셰이프를 안으로 들여 이웃 조각과 겹치지 않게 한다
            static constexpr float32 kMinPushSquared        = 1.0e-8f;
            static constexpr float32 kPushJitter            = 0.25f; ///< 흩는 방향을 조금 비튼다
            static constexpr float32 kRotationChangeEpsilon = 1.0e-7f;
            static constexpr int32   kNoParent              = -1; ///< 조각 본은 모두 루트다

            /** @brief 잎이 가장 낮은 면에서 @p tolerance(월드 미터) 안에 닿는지 반환합니다(`Bottom` 모드). @p scale 은 오브젝트의 고른 배율입니다. */
            static bool isBottomLeaf( const FractureAsset& asset, uint32 leaf, float32 tolerance, float32 scale )
            {
                return asset._listPiece[leaf]._boundsMin._y <= asset._boundsMin._y + tolerance / scale;
            }

            /** @brief 메시 공간 점이 앵커 볼륨(오브젝트 로컬 상자) 하나라도 안에 있는지 반환합니다. 경계는 안으로 칩니다. */
            static bool isInsideAnyVolume( const float3& point, vector_reference<const FractureAnchorVolume> listVolume )
            {
                for ( const FractureAnchorVolume& volume : listVolume )
                {
                    const float3 delta = point - volume._center;
                    const bool   bIn   = MathUtil::abs( delta._x ) <= volume._halfExtents._x && MathUtil::abs( delta._y ) <= volume._halfExtents._y &&
                                         MathUtil::abs( delta._z ) <= volume._halfExtents._z;
                    if ( bIn )
                        return true;
                }
                return false;
            }

            /**
             * @brief 잎마다 앵커 여부(1 = 앵커)를 정합니다(물리를 모르는 순수 계산). 모드의 판정에 앵커 볼륨(무게 중심 기준)을 더합니다.
             * @param listWorldContact `World` 모드에서 잎마다 다른 오브젝트의 정적 바디에 닿았는지입니다. 다른 모드이거나 물을 수 없으면 비워 둡니다.
             */
            static void computeAnchors( const FractureAsset& asset, FractureAnchorMode mode, float32 tolerance, float32 scale,
                                        vector_reference<const FractureAnchorVolume> listVolume, vector_reference<const uint8> listWorldContact,
                                        vector<uint8>& outListAnchor )
            {
                outListAnchor.assign( asset.getPieceCount(), 0 );
                for ( uint32 leaf = 0; leaf < asset.getPieceCount(); ++leaf )
                {
                    bool bAnchored = false;
                    if ( mode == FractureAnchorMode::Bottom )
                        bAnchored = isBottomLeaf( asset, leaf, tolerance, scale );
                    else if ( mode == FractureAnchorMode::World )
                        bAnchored = leaf < listWorldContact.size() && listWorldContact[leaf] != 0;
                    bAnchored           = bAnchored || isInsideAnyVolume( asset._graph._listNode[leaf]._centroid, listVolume );
                    outListAnchor[leaf] = bAnchored ? 1 : 0;
                }
            }

            static constexpr StateFormatDesc kStateFormat{ "FRST" };

            static constexpr uint32   kBakeAfterStillFrames  = 30;
            static constexpr uint32   kBakeLaunchStillFrames = kBakeAfterStillFrames / 2;         ///< 굽기를 워커에 넘기는 프레임이다. 남은 절반이 워커의 시간이다.
            static constexpr Duration kSpawnGraceTime        = Duration::fromMilliseconds( 300 ); ///< 갓 생성된 조각끼리의 충돌을 피해로 보지 않는 시간(초)이다.
            /// 미리 짓기 예산을 다시 채우는 창이다. 한 프레임(60 Hz 16.7 ms · 240 Hz 4.2 ms)보다 짧아 보통 프레임마다 채워지고, 아주 빠른 프레임에서는 몇 프레임에 한 번이 된다.
            static constexpr Duration kLeafWarmInterval = Duration::fromMilliseconds( 4 );

            /** @brief 지금 창의 준비 예산입니다. 결정적 실행이면 무제한이라 창과 무관하게 다 한다(정책이 창 안에서 켜져도 `refill` 이 다시 채운다). */
            static FrameTimeBudget& refillWarmBudget()
            {
                const int32 budgetMicroseconds = gv_fractureShapeWarmMicroseconds;
                return t_leafWarmBudget.refill( kLeafWarmInterval, Duration::fromMicroseconds( budgetMicroseconds ) );
            }

            static float32 getAngleZ( const quaternion& rotation )
            {
                const float3 axis = rotation.getRightVector();
                return MathUtil::atan2( axis._y, axis._x );
            }

            static quaternion makeRotationZ( float32 angle ) { return quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, angle ); }

            /** @brief 조각 @p piece 의 삼각형 중 표면 슬롯이 @p slot 인 것마다 @p visit( 첫 정점 번호 ) 를 부릅니다. */
            template <typename TVisit>
            static void forEachSlotTriangle( const FractureAsset& asset, uint32 piece, FractureSurfaceSlot slot, TVisit&& visit )
            {
                const FractureAsset::Piece& range = asset._listPiece[piece];
                for ( uint32 vertex = range._firstVertex; vertex < range._firstVertex + range._vertexCount; vertex += 3 )
                {
                    if ( asset._listTriangleSlot[vertex / 3] == static_cast<uint8>( slot ) )
                        visit( vertex );
                }
            }
        };

        /** @brief 3D(Jolt) 자세 · 속도는 그대로 넘긴다. */
        struct FracturePhysicsAxes3D
        {
            static float3     toVector( const float3& value ) { return value; }
            static quaternion toRotation( const quaternion& rotation ) { return rotation; }
            static float3     toAngular( const float3& value ) { return value; }
            static float3     fromVector( const float3& value, float32 /*depth*/ ) { return value; }
            static quaternion fromRotation( const quaternion& rotation ) { return rotation; }
            static float3     fromAngular( const float3& value ) { return value; }
            static float32    computeVolumeScale( float32 scale ) { return scale * scale * scale; }

            /** @brief 앵커 World 판정에 쓸 잎 껍질입니다(조금 줄여 맞닿은 면은 닿지 않게). */
            static PhysicsShapeDesc3D makeQueryShape( const FractureAsset& asset, uint32 leaf, float32 scale )
            {
                PhysicsShapeDesc3D shape;
                shape._type = PhysicsShapeType3D::ConvexHull;
                FractureLeafShapeCacheSubsystem::Manager::makeLeafHull( asset, leaf, scale, -FractureBaseComponentInternal::kLeafHullInset, shape._listPoint );
                return shape;
            }
        };

        /** @brief 2D(Box2D)는 XY 평면과 Z 축 회전을 쓴다. 껍질은 XY 볼록 다각형(최대 8 점)이고, 깊이(Z)는 오브젝트의 값을 그대로 둔다. */
        struct FracturePhysicsAxes2D
        {
            static float2     toVector( const float3& value ) { return float2{ value._x, value._y }; }
            static float32    toRotation( const quaternion& rotation ) { return FractureBaseComponentInternal::getAngleZ( rotation ); }
            static float32    toAngular( const float3& value ) { return value._z; }
            static float3     fromVector( const float2& value, float32 depth ) { return float3{ value._x, value._y, depth }; }
            static quaternion fromRotation( float32 angle ) { return FractureBaseComponentInternal::makeRotationZ( angle ); }
            static float3     fromAngular( float32 value ) { return float3{ 0.0f, 0.0f, value }; }
            static float32    computeVolumeScale( float32 scale ) { return scale * scale; }

            static PhysicsShapeDesc2D makeQueryShape( const FractureAsset& asset, uint32 leaf, float32 scale )
            {
                vector<float3> listPoint;
                FractureLeafShapeCacheSubsystem::Manager::makeLeafHull( asset, leaf, scale, -FractureBaseComponentInternal::kLeafHullInset, listPoint );
                PhysicsShapeDesc2D shape;
                shape._type = PhysicsShapeType2D::Polygon;
                FractureLeafShapeCacheSubsystem::Manager::makeConvexPolygon( listPoint, PhysicsShapeDesc2D::kMaxPolygonPointCount, shape._listPoint );
                return shape;
            }
        };

        /**
         * @brief 조각 바디 어댑터입니다(@p TDimension 의 씬, @p TAxes 가 3D 자세 · 속도와 씬 값을 오간다). 3D · 2D 가 같은 몸통을 쓴다.
         * @details 2D 의 깊이(Z)는 마지막으로 바디를 만든 자리의 것이다 — 자세를 읽을 때 되돌려 준다(3D 는 쓰지 않는다).
         */
        template <typename TDimension, typename TAxes>
        class FracturePhysics final : public IFracturePhysics
        {
        public:
            using Scene    = typename TDimension::Scene;
            using Vector   = typename TDimension::Vector;
            using Rotation = typename TDimension::Rotation;
            using BodyDesc = PhysicsBodyDesc<TDimension>;

            explicit FracturePhysics( Scene& scene )
                : _scene{ scene }
                , _depth{ 0.0f }
            {
            }

            void acquireLeafShapes( FractureLeafShapeCacheSubsystem& table, const shared_ptr<const FractureAsset>& asset, float32 scale, float32 shrink, const hashed_string& material ) override
            {
                _leafShapes = table.getOrCreate( _scene, asset, scale, shrink, material );
            }

            void createStaticLeafBodies( vector_reference<const uint32> listLeaf, const float3& position, const quaternion& rotation, uint8 layer, uint64 userData,
                                         vector<PhysicsBodyHandle>& outListBody ) override
            {
                _depth = position._z;
                vector<BodyDesc> listDesc;
                listDesc.reserve( listLeaf.size() );
                for ( const uint32 leaf : listLeaf )
                {
                    BodyDesc desc;
                    desc._sharedShape = _leafShapes->getOrCreateShape( leaf );
                    desc._position    = TAxes::toVector( position );
                    desc._rotation    = TAxes::toRotation( rotation );
                    desc._type        = PhysicsBodyType::Static;
                    desc._layer       = layer;
                    desc._userData    = userData;
                    desc._material    = _leafShapes->getMaterial();
                    listDesc.push_back( desc );
                }
                _scene.createBodies( listDesc, outListBody );
            }

            PhysicsBodyHandle createGroupBody( vector_reference<const uint32> listLeaf, const float3& position, const quaternion& rotation, float32 mass,
                                               const float3& linearVelocity, const float3& angularVelocity, uint8 layer, uint64 userData, PhysicsShapeHandle& outShape ) override
            {
                _depth = position._z;
                BodyDesc desc;
                outShape = PhysicsShapeHandle{};
                if ( listLeaf.size() == 1 )
                {
                    desc._sharedShape = _leafShapes->getOrCreateShape( listLeaf[0] );
                }
                else
                {
                    // 만들어 둔 잎 껍질을 묶기만 한다. 껍질을 다시 만들면 덩어리마다 잎 수 × 수십 us 가 든다.
                    vector<PhysicsShapeHandle> listChild;
                    listChild.reserve( listLeaf.size() );
                    for ( const uint32 leaf : listLeaf )
                    {
                        listChild.push_back( _leafShapes->getOrCreateShape( leaf ) );
                    }
                    outShape          = _scene.createCompoundShape( listChild );
                    desc._sharedShape = outShape;
                }
                desc._position        = TAxes::toVector( position );
                desc._rotation        = TAxes::toRotation( rotation );
                desc._linearVelocity  = TAxes::toVector( linearVelocity );
                desc._angularVelocity = TAxes::toAngular( angularVelocity );
                desc._mass            = mass;
                desc._layer           = layer;
                desc._userData        = userData;
                desc._material        = _leafShapes->getMaterial();
                desc._type            = PhysicsBodyType::Dynamic;
                return _scene.createBody( desc );
            }

            void destroyBodies( vector_reference<const PhysicsBodyHandle> listBody ) override { _scene.destroyBodies( listBody ); }
            void destroyShape( PhysicsShapeHandle shape ) override { _scene.destroyShape( shape ); }

            [[nodiscard]] bool readPose( PhysicsBodyHandle body, float3& outPosition, quaternion& outRotation ) const override
            {
                Vector   position{};
                Rotation rotation{};
                if ( _scene.tryGetBodyTransform( body, position, rotation ) == false )
                    return false;
                outPosition = TAxes::fromVector( position, _depth );
                outRotation = TAxes::fromRotation( rotation );
                return true;
            }

            void readVelocity( PhysicsBodyHandle body, float3& outLinear, float3& outAngular ) const override
            {
                outLinear  = TAxes::fromVector( _scene.getLinearVelocity( body ), 0.0f );
                outAngular = TAxes::fromAngular( _scene.getAngularVelocity( body ) );
            }

            bool isSleeping( PhysicsBodyHandle body ) const override { return _scene.isBodySleeping( body ); }

            void addImpulseAtPoint( PhysicsBodyHandle body, const float3& impulse, const float3& point ) override
            {
                _scene.addImpulseAtPoint( body, TAxes::toVector( impulse ), TAxes::toVector( point ) );
            }

            void setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) override { _scene.setBodyEnabled( body, bEnabled ); }
            void setBodyKinematic( PhysicsBodyHandle body ) override { _scene.setBodyType( body, PhysicsBodyType::Kinematic ); }

            void moveKinematic( PhysicsBodyHandle body, const float3& position, const quaternion& rotation, float32 deltaTime ) override
            {
                _scene.moveKinematic( body, TAxes::toVector( position ), TAxes::toRotation( rotation ), deltaTime );
            }

            bool overlapsStaticWorld( const FractureAsset& asset, uint32 leaf, float32 scale, const float3& position, const quaternion& rotation,
                                      uint64 ignoreUserData ) const override
            {
                const typename TDimension::ShapeDesc shape = TAxes::makeQueryShape( asset, leaf, scale );
                vector<PhysicsBodyHandle>            listBody;
                (void)_scene.overlapShape( shape, TAxes::toVector( position ), TAxes::toRotation( rotation ), PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, listBody );
                return ContainerUtil::containsIf( listBody, [&]( const PhysicsBodyHandle& body )
                { return _scene.getBodyType( body ) == PhysicsBodyType::Static && _scene.getBodyUserData( body ) != ignoreUserData; } );
            }

            float32 computeVolumeScale( float32 scale ) const override { return TAxes::computeVolumeScale( scale ); }

        private:
            Scene&  _scene;
            float32 _depth; ///< 2D 바디의 깊이(Z) — 3D 는 쓰지 않는다
        };

        using FracturePhysics3D = FracturePhysics<PhysicsDimension3D, FracturePhysicsAxes3D>;
        using FracturePhysics2D = FracturePhysics<PhysicsDimension2D, FracturePhysicsAxes2D>;
    } // namespace

    // --- EventLog ---------------------------------------------------------------------------------------------------------------

    FractureBaseComponent::EventLog::EventLog()
        : _listEntry{}
        , _firstEvent{ 0 }
    {
    }

    void FractureBaseComponent::EventLog::restart( uint32 firstEvent )
    {
        _listEntry.clear();
        _firstEvent = firstEvent;
    }

    void FractureBaseComponent::EventLog::record( const DestructionDamageEvent& event, const optional<FractureGroupPose>& groupPose )
    {
        if ( _listEntry.size() >= kMaxEvents )
        {
            constexpr size_t kDropCount = kMaxEvents / 2;
            _listEntry.erase( _listEntry.begin(), _listEntry.begin() + kDropCount );
            _firstEvent += static_cast<uint32>( kDropCount );
        }
        _listEntry.push_back( Entry{ event, groupPose } );
    }

    // --- GroupBodies ------------------------------------------------------------------------------------------------------------

    FractureBaseComponent::GroupBodies::GroupBodies()
        : _physics{}
        , _listGroup{}
        , _listLeafStaticBody{}
        , _listGroupOfLeaf{}
        , _objectPose{}
        , _intactLinearVelocity{}
        , _intactAngularVelocity{}
        , _leafShapeScale{ 0.0f }
        , _nextSpawnOrder{ 0 }
        , _debrisOwner{ DebrisOwnerID::None }
        , _bPoseDirty{ SW_FALSE }
    {
    }

    FractureBaseComponent::GroupBodies::~GroupBodies() = default;

    bool FractureBaseComponent::GroupBodies::createPhysics( ScenePhysicsSubsystem& scene, bool b2D )
    {
        if ( _physics != nullptr )
            return true;
        if ( b2D )
        {
            IPhysicsScene2D* pScene = scene.getScene2D();
            if ( pScene != nullptr )
                _physics = make_unique<FracturePhysics2D>( *pScene );
        }
        else
        {
            IPhysicsScene3D* pScene = scene.getScene3D();
            if ( pScene != nullptr )
                _physics = make_unique<FracturePhysics3D>( *pScene );
        }
        return _physics != nullptr;
    }

    void FractureBaseComponent::GroupBodies::release( ScenePhysicsSubsystem* pScene )
    {
        if ( _physics == nullptr )
            return;
        DebrisBudget*             pBudget = pScene != nullptr ? &pScene->getDebrisBudget() : nullptr;
        vector<PhysicsBodyHandle> listDestroy;
        for ( GroupState& group : _listGroup )
        {
            releaseGroup( group, pBudget, listDestroy );
        }
        for ( PhysicsBodyHandle& body : _listLeafStaticBody )
        {
            if ( body.isValid() )
                listDestroy.push_back( body );
            body = PhysicsBodyHandle{};
        }
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        // 장부의 이 주인 몫을 한 번에 내린다.
        if ( pBudget != nullptr && _debrisOwner != DebrisOwnerID::None )
            pBudget->removeOwner( _debrisOwner );
        _debrisOwner = DebrisOwnerID::None;
        _physics->releaseLeafShapes();
        _physics.reset();
        _leafShapeScale = 0.0f;
    }

    void FractureBaseComponent::GroupBodies::reset( uint32 leafCount )
    {
        _listLeafStaticBody.assign( leafCount, PhysicsBodyHandle{} );
        _leafShapeScale = 0.0f;
    }

    void FractureBaseComponent::GroupBodies::prepareLeafShapes( FractureLeafShapeCacheSubsystem* pTable, const shared_ptr<const FractureAsset>& asset, const DestructionProfile& profile,
                                                                float32 scale )
    {
        const bool bLeafShapesCurrent = _physics == nullptr || pTable == nullptr || scale == _leafShapeScale;
        if ( bLeafShapesCurrent )
            return;
        _physics->acquireLeafShapes( *pTable, asset, scale, profile._debris._hullShrink, profile._root._physicsMaterial );
        _leafShapeScale = scale;
    }

    void FractureBaseComponent::GroupBodies::warmLeafShapes()
    {
        FractureLeafShapeCacheSubsystem::Manager* pLeafShapes    = _physics != nullptr ? _physics->findLeafShapes() : nullptr;
        const bool                                bNothingToWarm = pLeafShapes == nullptr || gv_fractureShapeWarmMicroseconds <= 0 || pLeafShapes->isWarmFinished();
        if ( bNothingToWarm )
            return;
        FrameTimeBudget& budget = FractureBaseComponentInternal::refillWarmBudget();
        if ( budget.isExhausted() )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureWarm" );
        budget.start();
        const uint32 createdCount = pLeafShapes->warm( budget );
        budget.stop();
        SW_PROFILE_COUNT( "GT.Scene.tick.physics.fractureWarmShapes", createdCount );
    }

    bool FractureBaseComponent::GroupBodies::isLeafShapesReady() const
    {
        const FractureLeafShapeCacheSubsystem::Manager* pLeafShapes = _physics != nullptr ? _physics->findLeafShapes() : nullptr;
        return pLeafShapes == nullptr || pLeafShapes->isWarmFinished();
    }

    void FractureBaseComponent::GroupBodies::activate( const ObjectPose& pose, const float3& linearVelocity, const float3& angularVelocity )
    {
        _objectPose            = pose;
        _intactLinearVelocity  = linearVelocity;
        _intactAngularVelocity = angularVelocity;
        _bPoseDirty            = SW_TRUE;
    }

    bool FractureBaseComponent::GroupBodies::applyChange( const SpawnContext& context, const DestructionChange& change, const DestructionDamageEvent& event, uint64 scatterSeed )
    {
        vector<PhysicsBodyHandle> listDestroy;
        vector<GroupState>        listRemoved;
        // 갓 쪼갰으면 그룹 상태가 아직 없다. 모든 그룹이 오브젝트 자세에서 새로 생성된다.
        const bool bFirst = _listGroup.empty();
        removeGroups( change, context._scene.getDebrisBudget(), listDestroy, listRemoved );

        vector<uint32> listCreated;
        if ( bFirst )
        {
            for ( const DestructionGroup& group : context._state.getGroups() )
            {
                listCreated.push_back( group._id );
            }
        }
        else
        {
            listCreated = change._listCreatedGroup;
        }

        // 붙어 있던 것이 갈라지거나 떨어졌는지 본다. 떨어진 덩어리끼리의 갈라짐은 세지 않는다.
        bool bAnchoredChanged = bFirst;
        for ( const GroupState& removed : listRemoved )
        {
            bAnchoredChanged = bAnchoredChanged || removed._bAnchored == SW_TRUE;
        }
        DestructionRandom random{ scatterSeed };
        {
            // 떨어진 그룹마다 바디를 하나씩 만든다(`createGroupBody` → `createBody`. 붙은 잎의 정적 바디만 `createBodies` 로 묶어 넣는다) — 그룹 수에 비례하는지 이 구간이 보인다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.groupBodies" );
            for ( const uint32 groupID : listCreated )
            {
                const DestructionGroup* pGroup = context._state.findGroup( groupID );
                if ( pGroup == nullptr )
                    continue;
                createGroup( context, *pGroup, bFirst, listRemoved, event, random );
                bAnchoredChanged = bAnchoredChanged || pGroup->_bAnchored == SW_TRUE;
            }
        }
        VectorUtil::sort( _listGroup, []( const GroupState& lhs, const GroupState& rhs )
        { return lhs._groupID < rhs._groupID; } );
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.staticBodies" ); // 정적 바디 맞추기 · 바디 지우기 · 잎 표
        applyGroupLayout( context, listDestroy );
        return bAnchoredChanged;
    }

    void FractureBaseComponent::GroupBodies::restore( const SpawnContext& context, const vector<FractureGroupPose>& listPose, const WorldOrigin& origin, bool bFollowSender )
    {
        vector<PhysicsBodyHandle> listDestroy;
        for ( GroupState& group : _listGroup )
        {
            releaseGroup( group, &context._scene.getDebrisBudget(), listDestroy );
        }
        _listGroup.clear();
        for ( const DestructionGroup& source : context._state.getGroups() )
        {
            GroupState group;
            group._groupID                 = source._id;
            group._position                = _objectPose._position;
            group._rotation                = _objectPose._rotation;
            group._bAnchored               = source._bAnchored;
            const FractureGroupPose* pPose = VectorUtil::findSortedBy<&FractureGroupPose::_groupID>( listPose, source._id );
            const bool               bGone = pPose != nullptr && pPose->_bGone == SW_TRUE;
            if ( group._bAnchored == SW_FALSE && bGone )
            {
                group._bGone = SW_TRUE;
                group._fade  = 0.0f;
            }
            else if ( group._bAnchored == SW_FALSE )
            {
                if ( pPose != nullptr )
                {
                    group._position = origin.toLocal( pPose->_position );
                    group._rotation = pPose->_rotation;
                }
                spawnBody( context, source, float3{}, float3{}, group );
                const bool bChunk     = group._volume >= context._state.getProfile()._debris._keepCollisionVolume;
                const bool bKinematic = bFollowSender && pPose != nullptr && bChunk && group._body.isValid();
                if ( bKinematic )
                {
                    _physics->setBodyKinematic( group._body );
                    group._bDriven       = SW_TRUE;
                    group._drivePosition = group._position;
                    group._driveRotation = group._rotation;
                }
            }
            _listGroup.push_back( group );
        }
        applyGroupLayout( context, listDestroy );
    }

    bool FractureBaseComponent::GroupBodies::update( float32 deltaTime, const DestructionDebrisParams& debris, DebrisBudget& budget )
    {
        vector<PhysicsBodyHandle> listDestroy;
        uint32                    liveBodyCount = 0;
        bool                      bMoved        = advance( deltaTime, debris, budget, listDestroy, liveBodyCount );
        bMoved                                  = evictOverBudget( debris, budget, liveBodyCount, listDestroy ) || bMoved;
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        return bMoved;
    }

    void FractureBaseComponent::GroupBodies::moveDrivenBodies( float32 fixedDeltaTime )
    {
        if ( _physics == nullptr )
            return;
        for ( const GroupState& group : _listGroup )
        {
            if ( group._bDriven == SW_TRUE && group._body.isValid() )
                _physics->moveKinematic( group._body, group._drivePosition, group._driveRotation, fixedDeltaTime );
        }
    }

    void FractureBaseComponent::GroupBodies::applyDriveTargets( const DestructionState& state, const vector<FractureGroupPose>& listTarget, const WorldOrigin& origin )
    {
        for ( const FractureGroupPose& target : listTarget )
        {
            GroupState*             pGroup     = findGroupState( target._groupID );
            const DestructionGroup* pStructure = state.findGroup( target._groupID );
            const bool              bSkip      = pGroup == nullptr || pStructure == nullptr || pGroup->_bAnchored == SW_TRUE || pGroup->_bGone == SW_TRUE;
            if ( bSkip )
                continue;
            // 질량 중심에서 그룹 원점(오브젝트 원점이 있는 위치)으로 옮긴다.
            float3 localCenter{};
            (void)state.computeGroupMass( *pStructure, localCenter );
            if ( pGroup->_bDriven == SW_FALSE && pGroup->_body.isValid() )
                _physics->setBodyKinematic( pGroup->_body );
            pGroup->_bDriven       = SW_TRUE;
            pGroup->_drivePosition = origin.toLocal( target._center - float3::transform( localCenter * _objectPose._scale, target._rotation ) );
            pGroup->_driveRotation = target._rotation;
            if ( pGroup->_body.isValid() == false )
            {
                // 바디를 제거한(쉬는) 그룹은 자세만 옮긴다. 렌더링이 따라온다.
                pGroup->_position = pGroup->_drivePosition;
                pGroup->_rotation = target._rotation;
                _bPoseDirty       = SW_TRUE;
            }
        }
    }

    optional<FractureGroupPose> FractureBaseComponent::GroupBodies::syncHitGroup( uint32 groupID, const FractureGroupPose* pSenderPose, const WorldOrigin& origin )
    {
        GroupState* pHit          = groupID != 0 ? findGroupState( groupID ) : nullptr;
        const bool  bMoveToSender = pHit != nullptr && pHit->_bAnchored == SW_FALSE && pSenderPose != nullptr && pSenderPose->_groupID == groupID;
        if ( bMoveToSender )
        {
            pHit->_position = origin.toLocal( pSenderPose->_position );
            pHit->_rotation = pSenderPose->_rotation;
            if ( pHit->_bDriven == SW_TRUE )
            {
                pHit->_drivePosition = pHit->_position;
                pHit->_driveRotation = pHit->_rotation;
            }
            _bPoseDirty = SW_TRUE;
        }
        return makeEventGroupPose( pHit, origin );
    }

    void FractureBaseComponent::GroupBodies::applyWorldOffset( const float3& delta )
    {
        _objectPose._position += delta;
        for ( GroupState& group : _listGroup )
        {
            group._position += delta;
            group._drivePosition += delta;
        }
    }

    float32 FractureBaseComponent::GroupBodies::writePiecePoses( const FractureGraph& graph, vector<BoneTransform>& inoutListPiecePose )
    {
        const quaternion inverseObject = _objectPose._rotation.inverse();
        float32          maxOffset     = 0.0f; // 경계는 움직이지 않은 그룹까지 덮는다
        for ( const GroupState& group : _listGroup )
        {
            maxOffset = MathUtil::max( maxOffset, float3::getDistance( group._position, _objectPose._position ) / _objectPose._scale );
        }
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( inoutListPiecePose.size() ); ++leaf )
        {
            const uint32 groupIndex = leaf < _listGroupOfLeaf.size() ? _listGroupOfLeaf[leaf] : constant::InvalidIndex::kUint32;
            if ( groupIndex >= _listGroup.size() )
                continue;
            const GroupState& group = _listGroup[groupIndex];
            if ( _bPoseDirty == SW_FALSE && group._bPoseChanged == SW_FALSE )
                continue;
            const quaternion rotation = inverseObject * group._rotation;
            const float3     offset   = float3::transform( group._position - _objectPose._position, inverseObject ) / _objectPose._scale;
            const float32    scale    = group._bGone == SW_TRUE ? 0.0f : group._fade;
            inoutListPiecePose[leaf]  = RenderUnits::makeBoneTransform( graph._listNode[leaf]._centroid, rotation, offset, scale );
        }
        for ( GroupState& group : _listGroup )
        {
            group._bPoseChanged = SW_FALSE;
        }
        _bPoseDirty = SW_FALSE;
        return maxOffset;
    }

    bool FractureBaseComponent::GroupBodies::isFading() const
    {
        return VectorUtil::findIf( _listGroup, []( const GroupState& group )
        { return group._bFading == SW_TRUE; } ) != nullptr;
    }

    bool FractureBaseComponent::GroupBodies::isNewlySpawned( PhysicsBodyHandle body, Duration graceTime ) const
    {
        if ( body.isValid() == false )
            return false;
        const GroupState* pGroup = VectorUtil::findIf( _listGroup, [body]( const GroupState& group )
        { return group._body == body; } );
        return pGroup != nullptr && pGroup->_age < graceTime.toSecondsFloat32(); // 조각 나이 _age 가 float 누적기라 견주는 자리에서 한 번 되돌린다
    }

    void FractureBaseComponent::GroupBodies::collectPoses( const DestructionState& state, const WorldOrigin& origin, vector<FractureGroupPose>& outListPose ) const
    {
        outListPose.clear();
        for ( const GroupState& group : _listGroup )
        {
            if ( group._bAnchored == SW_TRUE )
                continue;
            FractureGroupPose pose;
            pose._position                     = origin.toAbsolute( group._position );
            pose._rotation                     = group._rotation;
            pose._center                       = pose._position;
            pose._groupID                      = group._groupID;
            const DestructionGroup* pStructure = state.findGroup( group._groupID );
            if ( pStructure != nullptr )
            {
                float3 localCenter{};
                (void)state.computeGroupMass( *pStructure, localCenter );
                pose._center = pose._position + float3::transform( localCenter * _objectPose._scale, group._rotation );
            }
            pose._volume   = group._volume;
            pose._bResting = ( group._body.isValid() == false || group._sleepTime > 0.0f ) ? SW_TRUE : SW_FALSE;
            pose._bGone    = group._bGone;
            pose._bDriven  = group._bDriven;
            pose._bHasBody = group._body.isValid() ? SW_TRUE : SW_FALSE;
            pose._layer    = group._layer;
            outListPose.push_back( pose );
        }
    }

    optional<DestructionDamageEvent> FractureBaseComponent::GroupBodies::makePointEvent( const DestructionState& state, const DestructionDamageEvent& source, const float3& worldPoint,
                                                                                         const float3& worldDirection, PhysicsBodyHandle hitBody ) const
    {
        const optional<uint32> groupID = findGroupOfBody( state, hitBody );
        const GroupState*      pGroup  = groupID.has_value() ? findGroupState( *groupID ) : nullptr;
        if ( pGroup == nullptr )
        {
            pGroup = VectorUtil::findIf( _listGroup, []( const GroupState& group )
            { return group._bAnchored == SW_TRUE; } );
        }
        if ( pGroup == nullptr )
            return nullopt;
        DestructionDamageEvent event = source;
        event._position              = toMeshSpace( *pGroup, worldPoint );
        event._direction             = float3::transform( worldDirection, pGroup->_rotation.inverse() );
        event._groupID               = pGroup->_groupID;
        event._radius                = ( source._type == DestructionDamageType::Impact ? state.getProfile()._impact._radius : source._radius ) / _objectPose._scale;
        return event;
    }

    void FractureBaseComponent::GroupBodies::collectRadialEvents( const DestructionState& state, const DestructionDamageEvent& source, const float3& worldCenter,
                                                                  vector<DestructionDamageEvent>& outListEvent ) const
    {
        const FractureGraph& graph  = state.getGraph();
        const float32        radius = source._radius / _objectPose._scale;
        for ( const GroupState& group : _listGroup ) // 잎은 그룹 하나에만 들어 폭발 하나가 보는 잎은 모두 합쳐 잎 수다
        {
            const DestructionGroup* pStructure = group._bGone == SW_TRUE ? nullptr : state.findGroup( group._groupID );
            if ( pStructure == nullptr )
                continue;
            const float3 center = toMeshSpace( group, worldCenter );
            bool         bReach = false;
            for ( const uint32 node : pStructure->_listNode )
            {
                const FractureGraph::Node& data = graph._listNode[node];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd() && bReach == false; ++leaf )
                {
                    bReach = float3::getDistance( graph._listNode[leaf]._centroid, center ) < radius;
                }
            }
            if ( bReach == false )
                continue;
            DestructionDamageEvent event = source;
            event._position              = center;
            event._radius                = radius;
            event._groupID               = group._groupID;
            outListEvent.push_back( event );
        }
    }

    void FractureBaseComponent::GroupBodies::removeGroups( const DestructionChange& change, DebrisBudget& budget, vector<PhysicsBodyHandle>& outListDestroy, vector<GroupState>& outListRemoved )
    {
        for ( const uint32 groupID : change._listRemovedGroup )
        {
            GroupState* pGroup = findGroupState( groupID );
            if ( pGroup == nullptr )
                continue;
            outListRemoved.push_back( *pGroup );
            releaseGroup( *pGroup, &budget, outListDestroy );
            VectorUtil::removeAt( _listGroup, static_cast<size_t>( pGroup - _listGroup.data() ) );
        }
    }

    void FractureBaseComponent::GroupBodies::releaseGroup( GroupState& inoutGroup, DebrisBudget* pBudget, vector<PhysicsBodyHandle>& outListDestroy )
    {
        if ( inoutGroup._body.isValid() )
        {
            outListDestroy.push_back( inoutGroup._body );
            if ( pBudget != nullptr && _debrisOwner != DebrisOwnerID::None )
                pBudget->removeBody( _debrisOwner, inoutGroup._groupID );
            inoutGroup._body = PhysicsBodyHandle{};
        }
        if ( inoutGroup._shape.isValid() )
        {
            _physics->destroyShape( inoutGroup._shape );
            inoutGroup._shape = PhysicsShapeHandle{};
        }
    }

    void FractureBaseComponent::GroupBodies::createGroup( const SpawnContext& context, const DestructionGroup& group, bool bFirst, const vector<GroupState>& listRemoved,
                                                          const DestructionDamageEvent& event, DestructionRandom& random )
    {
        GroupState created;
        created._groupID       = group._id;
        created._position      = _objectPose._position;
        created._rotation      = _objectPose._rotation;
        float3 linearVelocity  = bFirst ? _intactLinearVelocity : float3{};
        float3 angularVelocity = bFirst ? _intactAngularVelocity : float3{};
        for ( const GroupState& parent : listRemoved )
        {
            if ( parent._groupID != group._parentID )
                continue;
            created._position = parent._position;
            created._rotation = parent._rotation;
            if ( parent._body.isValid() )
            {
                // 부모 질량 중심의 속도 + 각속도 × (자식 질량 중심 - 부모 원점)이다. 떨어지던 덩어리가 갈라져도 같은 운동을 이어 간다.
                float3 parentLinear{};
                float3 parentAngular{};
                _physics->readVelocity( parent._body, parentLinear, parentAngular );
                float3 childCenter{};
                (void)context._state.computeGroupMass( group, childCenter );
                const float3 offset = float3::transform( childCenter * _objectPose._scale, parent._rotation );
                linearVelocity      = parentLinear + parentAngular.cross( offset );
                angularVelocity     = parentAngular;
            }
        }
        created._bAnchored = group._bAnchored;
        if ( created._bAnchored == SW_FALSE )
        {
            if ( event._impulse > 0.0f )
                linearVelocity += computeImpactVelocity( context._state, group, created._rotation, event, random );
            spawnBody( context, group, linearVelocity, angularVelocity, created );
        }
        _listGroup.push_back( created );
    }

    float3 FractureBaseComponent::GroupBodies::computeImpactVelocity( const DestructionState& state, const DestructionGroup& group, const quaternion& rotation, const DestructionDamageEvent& event,
                                                                      DestructionRandom& random ) const
    {
        float3        center{};
        const float32 groupMass = state.computeGroupMass( group, center ); // 질량과 중심은 한 번 훑어 함께 나온다
        float3        push      = event._type == DestructionDamageType::Radial ? ( center - event._position ) : event._direction;
        if ( push.getLengthSquared() < FractureBaseComponentInternal::kMinPushSquared )
            push = float3{ 0.0f, 1.0f, 0.0f };
        push = push.normalized();
        // 같은 시드와 같은 사건이면 같은 흩기가 나온다. 보기 좋게 조금 비틀지만 상태에는 영향이 없다.
        push            = ( push + random.nextPointInUnitSphere() * FractureBaseComponentInternal::kPushJitter ).normalized();
        float32 falloff = 1.0f;
        if ( event._type == DestructionDamageType::Radial && event._radius > 0.0f )
            falloff = MathUtil::max( 0.0f, 1.0f - float3::getDistance( center, event._position ) / event._radius );
        const float32 mass = groupMass * _physics->computeVolumeScale( _objectPose._scale );
        return float3::transform( push, rotation ) * ( event._impulse * falloff / MathUtil::max( mass, 1.0f ) );
    }

    void FractureBaseComponent::GroupBodies::spawnBody( const SpawnContext& context, const DestructionGroup& group, const float3& linearVelocity, const float3& angularVelocity, GroupState& inoutGroup )
    {
        const FractureGraph&      graph   = context._state.getGraph();
        const DestructionProfile& profile = context._state.getProfile();
        vector<uint32>            listLeaf;
        float32                   volume = 0.0f;
        for ( const uint32 node : group._listNode )
        {
            const FractureGraph::Node& data = graph._listNode[node];
            volume += data._volume;
            for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
            {
                listLeaf.push_back( leaf );
            }
        }
        inoutGroup._volume           = volume * _physics->computeVolumeScale( _objectPose._scale );
        inoutGroup._spawnOrder       = _nextSpawnOrder++;
        const bool            bChunk = inoutGroup._volume >= profile._debris._keepCollisionVolume;
        const optional<uint8> layer  = context._scene.resolveLayer( bChunk ? context._chunkLayer : context._debrisLayer );
        if ( layer.has_value() == false )
            return; // 프로필을 못 풀었다 — 조각 바디 없이 남는다(바디 생성 실패와 같은 길, `resolveLayer` 가 알렸다)
        inoutGroup._layer = *layer;
        inoutGroup._body  = _physics->createGroupBody( listLeaf, inoutGroup._position, inoutGroup._rotation, inoutGroup._volume * profile._root._density, linearVelocity, angularVelocity, *layer,
                                                       context._ownerObjectID, inoutGroup._shape );
        if ( inoutGroup._body.isValid() == false )
            return;
        // 씬의 파편 장부에 올린다. 충돌을 남기는 큰 덩어리보다 작은 것을 먼저 지운다.
        DebrisBudget& budget = context._scene.getDebrisBudget();
        if ( _debrisOwner == DebrisOwnerID::None )
            _debrisOwner = budget.addOwner();
        budget.addBody( _debrisOwner, inoutGroup._groupID, bChunk );
    }

    void FractureBaseComponent::GroupBodies::applyGroupLayout( const SpawnContext& context, vector<PhysicsBodyHandle>& inoutListDestroy )
    {
        syncStaticBodies( context, inoutListDestroy );
        if ( inoutListDestroy.empty() == false )
            _physics->destroyBodies( inoutListDestroy );
        const FractureGraph& graph = context._state.getGraph();
        _listGroupOfLeaf.assign( _listLeafStaticBody.size(), constant::InvalidIndex::kUint32 );
        for ( uint32 index = 0; index < static_cast<uint32>( _listGroup.size() ); ++index )
        {
            const DestructionGroup* pStructure = context._state.findGroup( _listGroup[index]._groupID );
            if ( pStructure == nullptr )
                continue;
            for ( const uint32 node : pStructure->_listNode )
            {
                const FractureGraph::Node& data = graph._listNode[node];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
                {
                    _listGroupOfLeaf[leaf] = index;
                }
            }
        }
        _bPoseDirty = SW_TRUE;
    }

    void FractureBaseComponent::GroupBodies::syncStaticBodies( const SpawnContext& context, vector<PhysicsBodyHandle>& inoutListDestroy )
    {
        vector<uint32> listCreate;
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listLeafStaticBody.size() ); ++leaf )
        {
            const DestructionGroup* pGroup     = context._state.findGroup( context._state.getGroupOfLeaf( leaf ) );
            const bool              bAnchored  = pGroup != nullptr && pGroup->_bAnchored == SW_TRUE;
            const bool              bHasStatic = _listLeafStaticBody[leaf].isValid();
            if ( bAnchored && bHasStatic == false )
            {
                listCreate.push_back( leaf );
            }
            else if ( bAnchored == false && bHasStatic )
            {
                inoutListDestroy.push_back( _listLeafStaticBody[leaf] );
                _listLeafStaticBody[leaf] = PhysicsBodyHandle{};
            }
        }
        if ( listCreate.empty() )
            return;
        const optional<uint8> layer = context._scene.resolveLayer( context._staticLayer );
        if ( layer.has_value() == false )
            return; // 앵커 잎이 정적 바디 없이 남는다 — 다음 동기화가 다시 본다(`resolveLayer` 가 알렸다)
        vector<PhysicsBodyHandle> listBody;
        _physics->createStaticLeafBodies( listCreate, _objectPose._position, _objectPose._rotation, *layer, context._ownerObjectID, listBody );
        for ( size_t index = 0; index < listCreate.size() && index < listBody.size(); ++index )
        {
            _listLeafStaticBody[listCreate[index]] = listBody[index];
        }
    }

    bool FractureBaseComponent::GroupBodies::advance( float32 deltaTime, const DestructionDebrisParams& debris, DebrisBudget& budget, vector<PhysicsBodyHandle>& outListDestroy,
                                                      uint32& outLiveBodyCount )
    {
        bool bMoved = false;
        for ( GroupState& group : _listGroup )
        {
            if ( group._bAnchored == SW_TRUE || group._bGone == SW_TRUE )
                continue;
            group._age += deltaTime;
            if ( group._body.isValid() )
            {
                float3     position{};
                quaternion rotation{};
                if ( _physics->readPose( group._body, position, rotation ) )
                {
                    // 마지막으로 쓴 자세와 견준다. 바뀌었을 때만 옮겨야 문턱보다 느린 움직임도 쌓여 그려진다.
                    const bool bChanged = float3::isWithinDistance( position, group._position, MathUtil::kLooseEpsilon ) == false ||
                                          MathUtil::abs( rotation.dot( group._rotation ) ) < 1.0f - FractureBaseComponentInternal::kRotationChangeEpsilon;
                    if ( bChanged )
                    {
                        bMoved              = true;
                        group._position     = position;
                        group._rotation     = rotation;
                        group._bPoseChanged = SW_TRUE;
                    }
                }
                group._sleepTime = _physics->isSleeping( group._body ) ? group._sleepTime + deltaTime : 0.0f;
                // 잠들어 쉰 덩어리다. 작은 것은 바디를 제거하고(자세 고정, 정적 렌더링에 합쳐진다), 큰 것은 잠든 바디로 충돌을 유지한다.
                const bool bRemoveOnSleep = group._sleepTime >= debris._sleepRemoveTime.toSecondsFloat32() && group._volume < debris._keepCollisionVolume;
                if ( bRemoveOnSleep )
                {
                    releaseGroup( group, &budget, outListDestroy );
                    group._bFrozen = SW_TRUE;
                }
            }
            const bool bSmall              = group._volume < debris._smallVolume;
            const bool bSmallDebrisExpired = bSmall && group._bFading == SW_FALSE && group._age >= debris._lifetime.toSecondsFloat32();
            if ( bSmallDebrisExpired )
                group._bFading = SW_TRUE;
            if ( group._bFading == SW_TRUE )
            {
                const float32 fadeSeconds = debris._fadeTime.toSecondsFloat32();
                group._fade               = fadeSeconds > 0.0f ? group._fade - deltaTime / fadeSeconds : 0.0f;
                group._bPoseChanged       = SW_TRUE;
                bMoved                    = true;
                if ( group._fade <= 0.0f )
                {
                    group._fade  = 0.0f;
                    group._bGone = SW_TRUE;
                    releaseGroup( group, &budget, outListDestroy );
                }
            }
            if ( group._body.isValid() )
                ++outLiveBodyCount;
        }
        return bMoved;
    }

    bool FractureBaseComponent::GroupBodies::evictOverBudget( const DestructionDebrisParams& debris, DebrisBudget& budget, uint32 liveBodyCount, vector<PhysicsBodyHandle>& outListDestroy )
    {
        bool bMoved = false;
        // 씬 예산: 장부가 씬 전체에서 고른(프레임 끝 훅 앞 — `ScenePhysicsSubsystem`) 이 오브젝트 몫을 지운다. 먼저 틱한 오브젝트가 남의 몫까지 치르지 않는다(감사 S-11).
        if ( _debrisOwner != DebrisOwnerID::None )
        {
            vector<uint32> listEvictGroup;
            budget.takeRemovals( _debrisOwner, listEvictGroup );
            for ( const uint32 groupID : listEvictGroup )
            {
                GroupState* pGroup = findGroupState( groupID );
                budget.removeBody( _debrisOwner, groupID ); // 그룹이 없어도 장부에서 뺀다 — 남으면 다음 프레임에 또 넘긴다
                if ( pGroup == nullptr || pGroup->_body.isValid() == false )
                    continue;
                pGroup->_bFading = SW_TRUE;
                releaseGroup( *pGroup, &budget, outListDestroy );
                --liveBodyCount;
                bMoved = true;
            }
        }
        // 오브젝트 예산(프로필의 maxBodies): 넘으면 이 오브젝트 안에서 오래된 것부터, 작은 것을 먼저 사라지게 한다.
        // 사라질 순서는 (큰 덩어리 여부, 생성 순서, 목록 위치)의 오름차순이다. 한 번 지울 때 바뀌는 것은 지운 덩어리뿐이라 한 번 정렬해 앞에서부터 꺼내면
        // 매번 전체를 훑는 것과 같은 순서이며(생성 순서가 같으면 앞선 목록 위치가 먼저), 초과분이 커도 O(N log N) 이다.
        vector<uint32> listEvictOrder;
        if ( liveBodyCount > debris._maxBodies )
        {
            for ( uint32 index = 0; index < static_cast<uint32>( _listGroup.size() ); ++index )
            {
                const GroupState& group = _listGroup[index];
                if ( group._body.isValid() && group._bFading == SW_FALSE )
                    listEvictOrder.push_back( index );
            }
            VectorUtil::sort( listEvictOrder, [this, &debris]( uint32 lhs, uint32 rhs )
            {
                const GroupState& left        = _listGroup[lhs];
                const GroupState& right       = _listGroup[rhs];
                const bool        bLeftLarge  = left._volume >= debris._keepCollisionVolume;
                const bool        bRightLarge = right._volume >= debris._keepCollisionVolume;
                if ( bLeftLarge != bRightLarge )
                    return bLeftLarge == false;
                if ( left._spawnOrder != right._spawnOrder )
                    return left._spawnOrder < right._spawnOrder;
                return lhs < rhs;
            } );
        }
        size_t evictCursor = 0;
        while ( liveBodyCount > debris._maxBodies )
        {
            if ( evictCursor >= listEvictOrder.size() )
                break;
            GroupState& oldest = _listGroup[listEvictOrder[evictCursor++]];
            oldest._bFading    = SW_TRUE;
            releaseGroup( oldest, &budget, outListDestroy );
            --liveBodyCount;
            bMoved = true;
        }
        return bMoved;
    }

    float3 FractureBaseComponent::GroupBodies::toMeshSpace( const GroupState& group, const float3& worldPoint ) const
    {
        return float3::transform( worldPoint - group._position, group._rotation.inverse() ) / _objectPose._scale;
    }

    // `_listGroup` 은 그룹 번호 오름차순이다(그룹 변경 뒤 정렬, 복원은 상태의 오름차순 그룹 순서) — 사건 · 충돌마다 부르는 곳이라 이분 탐색한다.
    FractureBaseComponent::GroupBodies::GroupState* FractureBaseComponent::GroupBodies::findGroupState( uint32 groupID )
    {
        return VectorUtil::findSortedBy<&GroupState::_groupID>( _listGroup, groupID );
    }

    const FractureBaseComponent::GroupBodies::GroupState* FractureBaseComponent::GroupBodies::findGroupState( uint32 groupID ) const
    {
        return VectorUtil::findSortedBy<&GroupState::_groupID>( _listGroup, groupID );
    }

    optional<FractureGroupPose> FractureBaseComponent::GroupBodies::makeEventGroupPose( const FractureBaseComponent::GroupBodies::GroupState* pHit, const WorldOrigin& origin )
    {
        if ( pHit == nullptr || pHit->_bAnchored != SW_FALSE )
            return nullopt;
        optional<FractureGroupPose> pose{ std::in_place };
        pose->_groupID  = pHit->_groupID;
        pose->_position = origin.toAbsolute( pHit->_position );
        pose->_rotation = pHit->_rotation;
        pose->_volume   = pHit->_volume;
        return pose;
    }

    optional<uint32> FractureBaseComponent::GroupBodies::findGroupOfBody( const DestructionState& state, PhysicsBodyHandle body ) const
    {
        if ( body.isValid() == false )
            return nullopt;
        for ( const GroupState& group : _listGroup )
        {
            if ( group._body == body )
                return group._groupID;
        }
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listLeafStaticBody.size() ); ++leaf )
        {
            if ( _listLeafStaticBody[leaf] == body )
                return state.getGroupOfLeaf( leaf );
        }
        return nullopt;
    }

    // --- RenderUnits ------------------------------------------------------------------------------------------------------------

    /**
     * @struct FractureBaseComponent::RenderUnits::PieceMeshes
     * @brief 에셋 하나의 조각 스켈레톤과 슬롯마다의 스킨드 메시 원본입니다. 생성자가 워커에 넘기고 `join` 이 합류합니다.
     * @details 에셋만으로 정해지는 값이다. 깨질 때 파괴물마다 지으면 삼각형 목록의 정점을 묶는 정렬과 탄젠트 계산이 깨지는 프레임에 몰린다(200 조각 벽 하나와 상자 · 통에 약 26 ms).
     *          그래서 같은 에셋의 파괴물이 한 벌을 나눠 쓰고, 온전한 동안 워커가 미리 짓는다(Chaos 가 렌더 데이터를 `UGeometryCollection` 에셋에 한 벌 두는 것과 같다).
     *          그리기에만 쓰는 값이라 구조 상태 · 바디 · 컴포넌트를 붙이는 프레임은 워커가 언제 끝나든 같다.
     */
    struct FractureBaseComponent::RenderUnits::PieceMeshes
    {
        struct Output
        {
            shared_ptr<const Skeleton> _skeleton{};
            shared_ptr<Mesh>           _arrSkinnedMesh[2]{}; ///< 슬롯(겉면, 안쪽 면)마다의 메시다. 그 슬롯의 삼각형이 없으면 nullptr 이다.
        };

        /** @brief 에셋마다 한 벌인 표의 정책입니다. 값이 에셋을 쥐므로 칸이 사는 동안 키 주소는 다시 쓰이지 않는다. */
        struct CachePolicy
        {
            using KeyType                                    = const FractureAsset*;
            using ValueType                                  = PieceMeshes;
            static constexpr const utf8*      kAssetTypeName = "FracturePieceMeshes";
            static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
            static constexpr MemoryTag        kMemoryTag     = MemoryTag::Mesh;
        };

        explicit PieceMeshes( const shared_ptr<const FractureAsset>& asset );

        /** @brief 워커를 기다린 뒤 지은 것을 돌려줍니다(게임 스레드). */
        const Output& join();
        /** @brief 워커가 끝나 `join` 이 기다리지 않으면 true 입니다. */
        bool isReady() const { return _job.isDone(); }
        /** @brief @p asset 의 한 벌을 나눠 받습니다. 쥔 쪽이 없으면 짓기 시작합니다. */
        static shared_ptr<PieceMeshes> getOrLaunch( const shared_ptr<const FractureAsset>& asset );

    private:
        /** @brief 워커 본문입니다. */
        static void build( const shared_ptr<const FractureAsset>& asset, Output& outMeshes );
        /** @brief 조각마다 루트 본 하나(이름 `piece<번호>`)를 둔 스켈레톤을 만듭니다. */
        static shared_ptr<Skeleton> createPieceSkeleton( const FractureAsset& asset );
        /** @brief 슬롯 하나의 삼각형을 조각 본에 가중치 1 로 묶은 스킨드 메시를 만듭니다. 그 슬롯의 삼각형이 없으면 nullptr 를 반환합니다. */
        static shared_ptr<Mesh> createSkinnedMesh( const FractureAsset& asset, FractureSurfaceSlot slot );

    private:
        const Output*                                             _pOutput; ///< 합류한 뒤의 `_job` 출력이다(`finish` 는 한 번만 내준다).
        SnapshotFrameJob<shared_ptr<const FractureAsset>, Output> _job;
    };

    FractureBaseComponent::RenderUnits::PieceMeshes::PieceMeshes( const shared_ptr<const FractureAsset>& asset )
        : _pOutput{ nullptr }
        , _job{ "FracturePieceMeshes", &PieceMeshes::build }
    {
        const auto fillInput = [&asset]( shared_ptr<const FractureAsset>& outInput, Output& )
        {
            outInput = asset;
            return true;
        };
        // Low 줄이다 — Normal 줄에 넘기면 같은 프레임의 다른 합류를 돕던 게임 스레드가 이 긴 일을 집어 짓는다(`FrameJob::launchBackground`).
        if ( FrameJob::isBackgroundAvailable() )
            _job.launchBackground( fillInput );
        else
            _job.launch( fillInput );
    }

    const FractureBaseComponent::RenderUnits::PieceMeshes::Output& FractureBaseComponent::RenderUnits::PieceMeshes::join()
    {
        if ( _pOutput == nullptr )
            _pOutput = _job.finish();
        return *_pOutput;
    }

    shared_ptr<FractureBaseComponent::RenderUnits::PieceMeshes> FractureBaseComponent::RenderUnits::PieceMeshes::getOrLaunch( const shared_ptr<const FractureAsset>& asset )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<CachePolicy>>().getOrCreate( asset.get(), [&asset]( const FractureAsset* )
        { return sw::make_shared<PieceMeshes>( asset ); } );
    }

    void FractureBaseComponent::RenderUnits::PieceMeshes::build( const shared_ptr<const FractureAsset>& asset, Output& outMeshes )
    {
        const ScopedMemoryTag     memoryScope{ CachePolicy::kMemoryTag }; // 캐시가 건 태그는 부른 스레드의 것이라 워커에서 다시 건다
        const FractureSurfaceSlot arrSlot[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
        outMeshes._skeleton                  = createPieceSkeleton( *asset );
        for ( uint32 slot = 0; slot < 2; ++slot )
        {
            outMeshes._arrSkinnedMesh[slot] = createSkinnedMesh( *asset, arrSlot[slot] );
        }
    }

    shared_ptr<Skeleton> FractureBaseComponent::RenderUnits::PieceMeshes::createPieceSkeleton( const FractureAsset& asset )
    {
        shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            StringBuilder<constant::buffer::kMax32> name;
            name.appendFormat( "piece%#", piece );
            const float3& centroid = asset._graph._listNode[piece]._centroid;
            BoneTransform reference;
            reference._translation = centroid;
            (void)skeleton->addBone( hashed_string( name.c_str() ), FractureBaseComponentInternal::kNoParent, reference );
        }
        return skeleton;
    }

    shared_ptr<Mesh> FractureBaseComponent::RenderUnits::PieceMeshes::createSkinnedMesh( const FractureAsset& asset, FractureSurfaceSlot slot )
    {
        vector<MeshVertex>     listVertex;
        vector<MeshSkinVertex> listSkin;
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            FractureBaseComponentInternal::forEachSlotTriangle( asset, piece, slot, [&]( uint32 firstVertex )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    listVertex.push_back( asset._listVertex[firstVertex + corner] );
                    MeshSkinVertex skin;
                    skin._arrJoint[0] = static_cast<uint16>( piece );
                    listSkin.push_back( skin );
                }
            } );
        }
        if ( listVertex.empty() )
            return nullptr;
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( listVertex ) );
        // 조각 뼈의 레퍼런스가 조각 중심이므로 역 바인드는 중심을 원점으로 옮긴다.
        MeshSkinBinding skinBinding{};
        skinBinding._listInverseBind.reserve( asset.getPieceCount() );
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            skinBinding._listInverseBind.push_back( float4x4::makeTranslation( -asset._graph._listNode[piece]._centroid ) );
        }
        if ( mesh->setSkin( std::move( listSkin ), std::move( skinBinding ) ) == false )
            return nullptr;
        MeshCache::initRHIOnWorker( *mesh );
        return mesh;
    }

    SW_BUILT_IN_ASSET_CACHE( FracturePieceMeshesCache, AssetCache<FractureBaseComponent::RenderUnits::PieceMeshes::CachePolicy> );

    /**
     * @struct FractureBaseComponent::RenderUnits::BakeJob
     * @brief 쉬는 자세의 정적 메시(슬롯마다)를 워커가 굽습니다.
     * @details 멈춘 지 `kBakeLaunchStillFrames` 프레임에 넘기고 `kBakeAfterStillFrames` 프레임에 합류한다. 그때도 굽는 중이면 기다리지 않고 끝난 뒤의 프레임에 바꿔 끼운다. 그 사이 움직이면 버린다.
     *          구운 자세는 워커가 언제 끝나든 같고, 결정적 실행은 바꿔 끼우는 프레임도 같다.
     */
    struct FractureBaseComponent::RenderUnits::BakeJob
    {
        struct Input
        {
            shared_ptr<const FractureAsset> _asset{};
            vector<BoneTransform>           _listPose{};
        };
        struct Output
        {
            shared_ptr<Mesh> _arrMesh[2]{}; ///< 슬롯(겉면, 안쪽 면)마다의 메시다. 남는 삼각형이 없으면 nullptr 이다.
        };

        static void bake( const Input& input, Output& outMeshes )
        {
            const ScopedMemoryTag     memoryScope{ MemoryTag::Mesh };
            const FractureSurfaceSlot arrSlot[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
            for ( uint32 slot = 0; slot < 2; ++slot )
            {
                outMeshes._arrMesh[slot] = createBakedMesh( *input._asset, arrSlot[slot], input._listPose );
            }
        }

        SnapshotFrameJob<Input, Output> _job{ "FractureBake", &BakeJob::bake };
    };

    FractureBaseComponent::RenderUnits::RenderUnits()
        : _listPiecePose{}
        , _pieceMeshes{}
        , _arrSkinnedUnit{}
        , _arrBakedUnit{}
        , _bakeJob{}
        , _stillFrameCount{ 0 }
        , _bBaked{ SW_FALSE }
    {
    }

    FractureBaseComponent::RenderUnits::~RenderUnits() = default;

    void FractureBaseComponent::RenderUnits::resetPiecePoses( const FractureAsset& asset )
    {
        _listPiecePose.clear();
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            _listPiecePose.push_back( makeBoneTransform( asset._graph._listNode[piece]._centroid, quaternion::Identity, float3{}, 1.0f ) );
        }
    }

    void FractureBaseComponent::RenderUnits::preparePieceMeshes( const shared_ptr<const FractureAsset>& asset )
    {
        _pieceMeshes = PieceMeshes::getOrLaunch( asset );
    }

    bool FractureBaseComponent::RenderUnits::isPieceMeshesReady() const
    {
        return _pieceMeshes == nullptr || _pieceMeshes->isReady();
    }

    void FractureBaseComponent::RenderUnits::update( GameObject& owner, const shared_ptr<const FractureAsset>& asset, GroupBodies& bodies, bool bMoved )
    {
        const bool bBaked = _bBaked == SW_TRUE;
        if ( bMoved || bodies.isPoseDirty() )
        {
            if ( bBaked )
                setBaked( owner, false );
            const float32 maxOffset = bodies.writePiecePoses( asset->_graph, _listPiecePose );
            writePoses( owner, *asset, maxOffset );
            _stillFrameCount = 0;
            return;
        }
        if ( bBaked || bodies.isFading() )
            return;
        ++_stillFrameCount;
        if ( _stillFrameCount == FractureBaseComponentInternal::kBakeLaunchStillFrames )
        {
            if ( _bakeJob == nullptr )
                _bakeJob = make_unique<BakeJob>();
            const auto fillInput = [&]( BakeJob::Input& outInput, BakeJob::Output& )
            {
                outInput._asset    = asset;
                outInput._listPose = _listPiecePose;
                return true;
            };
            if ( FrameJob::isBackgroundAvailable() )
                _bakeJob->_job.launchBackground( fillInput );
            else
                _bakeJob->_job.launch( fillInput );
        }
        else if ( _stillFrameCount >= FractureBaseComponentInternal::kBakeAfterStillFrames )
        {
            if ( _bakeJob->_job.isDone() || FrameJob::isBackgroundAvailable() == false )
                setBaked( owner, true );
        }
    }

    template <typename T>
    T* FractureBaseComponent::RenderUnits::findOwnedComponent( const GameObject& owner, TComponentHandle<T> handle )
    {
        GameObjectManager* pManager = owner.getMutableManager();
        return ( pManager != nullptr && handle.isValid() ) ? pManager->resolveComponent( handle ) : nullptr;
    }

    void FractureBaseComponent::RenderUnits::create( GameObject& owner, const MeshComponent* pIntact, const hashed_string& interiorMaterialPath )
    {
        const PieceMeshes::Output& meshes = _pieceMeshes->join();
        for ( uint32 slot = 0; slot < 2; ++slot )
        {
            if ( meshes._arrSkinnedMesh[slot] == nullptr )
                continue;
            SkeletalMeshComponent* pUnit = owner.addComponent<SkeletalMeshComponent>();
            if ( pUnit == nullptr )
                continue;
            pUnit->setTransient( true ); // 부서진 상태에서 다시 세우는 파생 — 저장 · 상태 해시에 넣지 않는다(그 메시는 파일이 아니라 실을 수도 없다)
            pUnit->setSkeleton( meshes._skeleton );
            pUnit->setMesh( meshes._arrSkinnedMesh[slot] );
            pUnit->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones );
            const bool bInterior = slot == 1 && interiorMaterialPath.empty() == false;
            if ( bInterior )
                pUnit->setMaterialPath( interiorMaterialPath.view() );
            else if ( pIntact != nullptr && pIntact->getMaterialPath().empty() == false )
                pUnit->setMaterialPath( pIntact->getMaterialPath().view() );
            else if ( pIntact != nullptr )
                pUnit->setMaterial( pIntact->getMaterial() );
            _arrSkinnedUnit[slot] = TComponentHandle<SkeletalMeshComponent>{ pUnit };
        }
    }

    void FractureBaseComponent::RenderUnits::writePoses( const GameObject& owner, const FractureAsset& asset, float32 maxOffset )
    {
        const float32 assetRadius = MathUtil::max( asset._boundsMax.getLength(), asset._boundsMin.getLength() );
        for ( const TComponentHandle<SkeletalMeshComponent>& handle : _arrSkinnedUnit )
        {
            SkeletalMeshComponent* pUnit = findOwnedComponent( owner, handle );
            if ( pUnit == nullptr )
                continue;
            Pose& pose = pUnit->getLocalPose();
            if ( pose.getBoneCount() != _listPiecePose.size() )
                continue;
            for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listPiecePose.size() ); ++leaf )
            {
                pose.setBoneTransform( leaf, _listPiecePose[leaf] );
            }
            pUnit->applyExternalPose();
            pUnit->setBoundsRadius( assetRadius + maxOffset );
            pUnit->markRenderStateDirty();
        }
    }

    void FractureBaseComponent::RenderUnits::setBaked( GameObject& owner, bool bBaked )
    {
        const BakeJob::Output* pMeshes = bBaked ? _bakeJob->_job.finish() : nullptr; // 멈춘 프레임을 세는 동안 넘겨 두었다(`update`)
        for ( uint32 slot = 0; slot < 2; ++slot )
        {
            SkeletalMeshComponent* pSkinned = findOwnedComponent( owner, _arrSkinnedUnit[slot] );
            if ( pSkinned == nullptr )
                continue;
            MeshComponent* pBaked = findOwnedComponent( owner, _arrBakedUnit[slot] );
            if ( bBaked && pBaked == nullptr )
            {
                pBaked = owner.addComponent<MeshComponent>();
                if ( pBaked == nullptr )
                    continue;
                pBaked->setTransient( true );
                if ( pSkinned->getMaterialPath().empty() == false )
                    pBaked->setMaterialPath( pSkinned->getMaterialPath().view() );
                else
                    pBaked->setMaterial( pSkinned->getMaterial() );
                _arrBakedUnit[slot] = TComponentHandle<MeshComponent>{ pBaked };
            }
            if ( bBaked )
            {
                const shared_ptr<Mesh>& baked = pMeshes->_arrMesh[slot];
                pBaked->setVisible( baked != nullptr );
                if ( baked != nullptr )
                    pBaked->setMesh( baked );
                pSkinned->setVisible( false );
            }
            else
            {
                if ( pBaked != nullptr )
                    pBaked->setVisible( false );
                pSkinned->setVisible( true );
            }
        }
        _bBaked = bBaked ? SW_TRUE : SW_FALSE;
    }

    shared_ptr<Mesh> FractureBaseComponent::RenderUnits::createBakedMesh( const FractureAsset& asset, FractureSurfaceSlot slot, vector_reference<const BoneTransform> listPose )
    {
        vector<MeshVertex> listVertex;
        for ( uint32 piece = 0; piece < asset.getPieceCount() && piece < listPose.size(); ++piece )
        {
            const BoneTransform& pose = listPose[piece];
            if ( pose._scale._x <= 0.0f )
                continue;
            const float3& centroid = asset._graph._listNode[piece]._centroid;
            FractureBaseComponentInternal::forEachSlotTriangle( asset, piece, slot, [&]( uint32 firstVertex )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    MeshVertex   baked    = asset._listVertex[firstVertex + corner];
                    const float3 local    = baked.getPosition() - centroid;
                    const float3 position = float3::transform( float3::multiply( local, pose._scale ), pose._rotation ) +
                                            pose._translation;
                    const float3 normal   = float3::transform( baked.getNormal(), pose._rotation );
                    baked.setPosition( position );
                    baked.setNormal( normal );
                    listVertex.push_back( baked );
                }
            } );
        }
        if ( listVertex.empty() )
            return nullptr;
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( listVertex ) );
        MeshCache::initRHIOnWorker( *mesh );
        return mesh;
    }

    BoneTransform FractureBaseComponent::RenderUnits::makeBoneTransform( const float3& centroid, const quaternion& rotation, const float3& offset, float32 scale )
    {
        BoneTransform transform;
        transform._rotation    = rotation;
        transform._scale       = float3{ scale, scale, scale };
        transform._translation = float3::transform( centroid, rotation ) + offset;
        return transform;
    }

    // --- NetworkSync ------------------------------------------------------------------------------------------------------------

    FractureBaseComponent::NetworkSync::NetworkSync()
        : _driveMutex{}
        , _listPendingDriveTarget{}
        , _mapPendingDriveSlot{}
        , _listRecentHash{}
    {
    }

    void FractureBaseComponent::NetworkSync::recordStateHash( uint32 eventCount, uint64 hash )
    {
        // 받는 쪽 컴포넌트만 처음 기록할 때 슬롯을 잡는다. 권한 쪽이나 파괴를 받지 않는 컴포넌트는 슬롯을 갖지 않는다.
        if ( _listRecentHash.getCapacity() != static_cast<int32>( kRecentHashCount ) )
            _listRecentHash.initialize( static_cast<int32>( kRecentHashCount ) );
        _listRecentHash.claim( eventCount ) = hash;
    }

    bool FractureBaseComponent::NetworkSync::tryGetStateHash( uint32 eventCount, uint64& outHash ) const
    {
        const uint64* pHash = _listRecentHash.find( eventCount );
        if ( pHash == nullptr )
            return false;
        outHash = *pHash;
        return true;
    }

    bool FractureBaseComponent::NetworkSync::queueDriveTarget( const FractureGroupPose& target )
    {
        scoped_lock<mutex> lock{ _driveMutex };
        const auto         slotIt = _mapPendingDriveSlot.find( target._groupID );
        if ( slotIt != _mapPendingDriveSlot.end() )
        {
            _listPendingDriveTarget[slotIt->second] = target; // 같은 그룹의 목표는 자리를 지켜 바꾼다(용량을 쓰지 않는다)
            return true;
        }
        if ( _listPendingDriveTarget.size() >= kMaxDriveTargets )
            return false;
        _mapPendingDriveSlot.emplace( target._groupID, static_cast<uint32>( _listPendingDriveTarget.size() ) );
        _listPendingDriveTarget.push_back( target );
        return true;
    }

    void FractureBaseComponent::NetworkSync::takeDriveTargets( vector<FractureGroupPose>& outListTarget )
    {
        outListTarget.clear();
        scoped_lock<mutex> lock{ _driveMutex };
        outListTarget.swap( _listPendingDriveTarget ); // 꺼내는 쪽이 준 버퍼의 용량을 다음 쌓기가 쓴다
        _mapPendingDriveSlot.clear();
    }

    void FractureBaseComponent::NetworkSync::writeSnapshot( const vector<uint8>& stateBytes, const vector<FractureGroupPose>& listPose, vector<uint8>& outBytes )
    {
        BitWriter writer;
        kFormat.write( writer );
        writer.writeBlob( stateBytes.data(), static_cast<int32>( stateBytes.size() ) );
        writer.writeVarUint( listPose.size() );
        for ( const FractureGroupPose& pose : listPose )
        {
            writer.writeVarUint( pose._groupID );
            writer.writeBits( pose._bGone == SW_TRUE ? 1u : 0u, 1 );
            if ( pose._bGone == SW_TRUE )
                continue;
            writer.writeFloat3( pose._position );
            writer.writeFloat( pose._rotation._x );
            writer.writeFloat( pose._rotation._y );
            writer.writeFloat( pose._rotation._z );
            writer.writeFloat( pose._rotation._w );
        }
        outBytes = writer.releaseBytes();
    }

    ReadResult FractureBaseComponent::NetworkSync::readSnapshot( const vector<uint8>& bytes, vector<uint8>& outStateBytes, vector<FractureGroupPose>& outListPose )
    {
        outStateBytes.clear();
        outListPose.clear();
        if ( bytes.size() > kMaxSnapshotBytes )
            return ReadResult::Invalid;
        BitReader reader( bytes.data(), static_cast<int32>( bytes.size() ) );
        if ( kFormat.check( reader ).has_value() == false )
            return ReadResult::Invalid;
        // 상태 바이트의 상한은 남은 바이트다(전체 길이는 위에서 `kMaxSnapshotBytes` 로 막았다).
        if ( reader.readBlob( outStateBytes, reader.getBitsRemaining() / 8 ) == false || outStateBytes.empty() )
        {
            outStateBytes.clear();
            return ReadResult::Invalid;
        }
        // 그룹마다 하나(상한 `kMaxDriveTargets`)이고 `collectGroupPoses` 는 번호 오름차순으로 쓴다 — 개수가 넘치거나 번호가 겹치거나 순서가 다르면 꾸민 바이트다. 번호 0 도 여기서 걸린다.
        const uint64 poseCount = reader.readVarUint();
        if ( poseCount > kMaxDriveTargets )
            return ReadResult::Invalid;
        uint32 previousGroupID = 0;
        for ( uint64 index = 0; index < poseCount && reader.hasFailed() == false; ++index )
        {
            FractureGroupPose pose;
            pose._groupID = reader.readVarUint<uint32>();
            pose._bGone   = reader.readBits( 1 ) != 0 ? SW_TRUE : SW_FALSE;
            if ( reader.hasFailed() == false && pose._groupID <= previousGroupID )
            {
                outListPose.clear();
                return ReadResult::Invalid;
            }
            previousGroupID = pose._groupID;
            if ( pose._bGone == SW_FALSE )
            {
                // 유한하지 않은 값은 읽기가 넘침으로 표시한다 — 아래에서 자세가 잘린 것으로 거절된다.
                pose._position     = reader.readFiniteFloat3();
                pose._rotation._x  = reader.readFiniteFloat();
                pose._rotation._y  = reader.readFiniteFloat();
                pose._rotation._z  = reader.readFiniteFloat();
                pose._rotation._w  = reader.readFiniteFloat();
                const bool bFinite = reader.hasFailed() == false;
                if ( bFinite == false )
                    break;
                if ( pose._rotation.isNormalized( MathUtil::kCoarseEpsilon ) == false )
                {
                    outListPose.clear();
                    return ReadResult::Invalid;
                }
            }
            outListPose.push_back( pose );
        }
        if ( reader.hasFailed() )
        {
            outListPose.clear();
            return ReadResult::Invalid;
        }
        return ReadResult::Read;
    }

    // --- 컴포넌트 ----------------------------------------------------------------------------------------------------------------

    FractureBaseComponent::FractureBaseComponent( GameObject& owner )
        : PhysicsComponent( owner, PhysicsComponentPhase::Body )
        , _bAuthority{ SW_TRUE }
        , _asset{}
        , _pLeafShapeTable{ nullptr }
        , _pProfile{}
        , _state{}
        , _eventLog{}
        , _groupBodies{}
        , _renderUnits{}
        , _networkSync{}
        , _restoredSnapshotBytes{}
        , _pendingDamage{}
        , _listDeferredDamage{}
        , _intactMesh{}
        , _profileReload{}
        , _dataLoads{}
        , _frameSimulatedTime{ 0.0f }
        , _bStateReady{ SW_FALSE }
        , _bFractured{ SW_FALSE }
        , _bFractureMissing{ SW_FALSE }
    {
    }

    FractureBaseComponent::~FractureBaseComponent()
    {
        _groupBodies.release( findScenePhysics() );
    }

    optional<FractureBaseComponent::ObjectPose> FractureBaseComponent::readObjectPose() const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            pScene = this;
        ObjectPose pose;
        float3     scale{};
        if ( PhysicsComponent::readWorldPose( *pScene, pose._position, pose._rotation, scale ) == false )
            return nullopt;
        // 크기는 절댓값의 평균이다 — 거울(X 음수)을 그대로 더하면 2D 에서 0 이 된다(예전에는 그것을 1 로 덮었다).
        const float3 absScale{ MathUtil::abs( scale._x ), MathUtil::abs( scale._y ), MathUtil::abs( scale._z ) };
        pose._scale = uses2DPhysics() ? ( absScale._x + absScale._y ) * 0.5f : ( absScale._x + absScale._y + absScale._z ) / FractureBaseComponentInternal::kAxisCount3D;
        return pose;
    }

    // --- 피해 받기 -------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::applyDamage( const DestructionDamageEvent& event )
    {
        PendingDamage pending;
        pending._type  = PendingDamage::Type::Mesh;
        pending._event = event;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::applyDamage( const DestructionDamageEvent& event, const FractureGroupPose& groupPose )
    {
        PendingDamage pending;
        pending._type          = PendingDamage::Type::Mesh;
        pending._event         = event;
        pending._groupPose     = groupPose;
        pending._bHasGroupPose = SW_TRUE;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::applyRadialDamageAtWorld( const float3& worldCenter, float32 radius, float32 strain, float32 impulse )
    {
        PendingDamage pending;
        pending._type           = PendingDamage::Type::WorldRadial;
        pending._absolutePoint  = getManagerWorldOrigin().toAbsolute( worldCenter );
        pending._event._radius  = radius;
        pending._event._strain  = strain;
        pending._event._impulse = impulse;
        pending._event._type    = DestructionDamageType::Radial;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::handleCollisionBegin( const CollisionInfo& collision )
    {
        const bool bIgnoreCollision = _bAuthority == false || _bStateReady == SW_FALSE || collision._impulse <= getProfile()._impact._minImpulse;
        if ( bIgnoreCollision )
            return;
        // 갓 갈라진 조각끼리는 맞닿은 채 생성된다. 그 밀어냄은 피해가 아니다(같은 오브젝트 조각끼리, 생성 후 kSpawnGraceTime 안).
        if ( collision._pOther == &getOwner() )
        {
            constexpr Duration kGraceTime = FractureBaseComponentInternal::kSpawnGraceTime;
            if ( _groupBodies.isNewlySpawned( collision._selfBody, kGraceTime ) || _groupBodies.isNewlySpawned( collision._otherBody, kGraceTime ) )
                return;
        }
        PendingDamage pending;
        pending._type           = PendingDamage::Type::WorldPoint;
        pending._absolutePoint  = getManagerWorldOrigin().toAbsolute( collision._point );
        pending._worldDirection = -collision._normal;
        pending._hitBody        = collision._selfBody;
        pending._event          = DestructionDamageEvent::makeImpactEvent( getProfile(), float3{}, float3{}, collision._impulse );
        if ( pending._event._strain <= 0.0f )
            return;
        queuePending( std::move( pending ) );
    }

    // --- 물리 프레임 -------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        if ( _groupBodies.createPhysics( physics, uses2DPhysics() ) == false )
            return;
        // 온전한 동안 데이터가 다시 읽혔으면(핫 리로드) 상태를 다시 시작한다. 쪼갠 뒤에는 현재 조각을 유지한다.
        const bool bDataStale        = isFractureStale() || isProfileStale();
        const bool bIntactStateStale = _bStateReady == SW_TRUE && _bFractured == SW_FALSE && bDataStale;
        if ( bIntactStateStale )
            _bStateReady = SW_FALSE;
        if ( _bFractureMissing == SW_TRUE && bDataStale == false )
            return;
        if ( _bStateReady == SW_FALSE )
        {
            // 읽는 중이면 다음 물리 프레임에 다시 본다. 여기서 `load` 하면 줄에 선 읽기를 게임 스레드가 집어 읽고 푼다. 그동안의 피해 · 스냅샷은 쌓여 있다.
            if ( _dataLoads.isLoading() )
                return;
            FrameTimeBudget& budget = FractureBaseComponentInternal::refillWarmBudget();
            if ( budget.isExhausted() )
                return;
            budget.start();
            const bool bStarted = initializeState();
            budget.stop();
            if ( bStarted == false )
                return;
        }
        processPendingEvents( physics );
        // 넘긴 사건이 있으면 자세 목표도 쌓아 둔다 — 목표의 그룹이 그 사건에서 생길 수 있고, 멈춘 덩어리의 자세는 다시 오지 않는다.
        if ( hasPendingDamage() == false )
        {
            vector<FractureGroupPose> listDrive;
            _networkSync.takeDriveTargets( listDrive );
            _groupBodies.applyDriveTargets( _state, listDrive, getManagerWorldOrigin() );
        }
        if ( _bFractured == SW_FALSE )
            _groupBodies.warmLeafShapes();
    }

    void FractureBaseComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        _groupBodies.moveDrivenBodies( context.getFixedDeltaTime().count() );
    }

    void FractureBaseComponent::onPostPhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        _frameSimulatedTime += physics.getStepClock().getTimer().getStep().count();
    }

    void FractureBaseComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        // 보간하지 않는다 — 조각 자세는 모은 시뮬레이션 시간으로 쓴다(`GroupBodies::update`)
        // 시작 훅이 아니라 쓰는 자리에서 비운다 — 미룬 스텝의 `onPostPhysicsStep` 은 다음 프레임의 시작 훅보다 먼저 온다.
        const float32 simulatedTime = std::exchange( _frameSimulatedTime, 0.0f );
        if ( _bFractured == SW_FALSE || _groupBodies.findPhysics() == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fracturePose" ); // 처리 시간은 계측이 잰다(런타임 칸으로 재지 않는다)
        const bool bMoved = _groupBodies.update( simulatedTime, getProfile()._debris, context.getPhysics().getDebrisBudget() );
        _renderUnits.update( getOwner(), _asset, _groupBodies, bMoved );
    }

    void FractureBaseComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        _groupBodies.release( &physics );
    }

    // --- 상태 -------------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        requestData();
    }

    void FractureBaseComponent::requestData()
    {
        if ( _bStateReady == SW_TRUE )
            return;
        AssetReadySet                               loads;
        const SharedAssetHandle<DestructionProfile> profileLoad = _profilePath.request();
        if ( profileLoad.isValid() )
            loads.add( profileLoad );
        requestFracture( loads );
        _dataLoads = std::move( loads ); // 앞서 받은 것은 새로 받은 뒤에 놓는다. 캐시는 약한 참조라 먼저 놓으면 다시 읽는다
    }

    bool FractureBaseComponent::initializeState()
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureState" );
        const AssetReadySet loads = std::move( _dataLoads ); // 아래 `load` 가 받을 때까지만 쥔다
        _profileReload.markSeen();                           // 데이터를 받지 못해도 세대를 적는다 — 세대가 바뀔 때까지 다시 묻지 않는다
        _asset            = loadFracture();
        _bFractureMissing = _asset == nullptr ? SW_TRUE : SW_FALSE;
        if ( _asset == nullptr )
            return false;
        // 프로필은 공유 캐시의 한 벌이다 — 같은 프로필을 쓰는 파괴 오브젝트가 파일을 다시 읽지 않는다. 구조 상태는 시작할 때의 값을 들고(결정적 재생 · 네트워크 해시),
        // 다시 읽은 횟수가 바뀌면 온전한 동안 상태를 다시 시작한다(`isProfileStale`). 읽지 못하면 코드 값으로 대신하지 않고 쪼개지 않는다.
        // 프로필은 필수 칸이다 - 비었으면 엔진 기본 프로필로 대신하지 않고 읽지 못한 것과 같이 쪼개지 않는다.
        const string& profilePath = _profilePath.path();
        _pProfile                 = nullptr;
        if ( profilePath.empty() == false )
            _pProfile = SharedAssetCache<DestructionProfile>::load( profilePath );
        if ( _pProfile == nullptr )
        {
            SW_LOG_ERROR_ID( "FractureComponent.DestructionProfileCouldNot", "'%#': destruction profile '%#' could not be read - the object stays intact", getOwnerName().c_str(),
                             profilePath.c_str() );
            _bFractureMissing = SW_TRUE;
            return false;
        }
        const optional<ObjectPose> pose = readObjectPose();
        if ( pose.has_value() == false )
            return false; // 배율 0 — 조각 크기를 정할 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 다시 세운다
        vector<uint8> listAnchor;
        computeAnchors( *pose, listAnchor );
        _state.initialize( _asset->_graph, *_pProfile, PhysicsSubsystem::getConfiguredGravityMagnitude(), listAnchor );
        _eventLog.restart( _state.getEventCount() ); // 다시 시작한 상태는 사건 0 번부터다 — 앞 상태의 기록이 남으면 사건 번호가 어긋난다
        _groupBodies.reset( _asset->getPieceCount() );
        _groupBodies.prepareLeafShapes( _pLeafShapeTable, _asset, getProfile(), pose->_scale );
        _renderUnits.resetPiecePoses( *_asset );
        _renderUnits.preparePieceMeshes( _asset );
        _bStateReady = SW_TRUE;
        return true;
    }

    void FractureBaseComponent::computeAnchors( const ObjectPose& pose, vector<uint8>& outListAnchor ) const
    {
        const FractureAsset& asset = *_asset;
        // World 모드의 "정적 월드에 닿았나" 는 물리 질의라 여기서 잎마다 묻는다. 판정은 FractureBaseComponentInternal::computeAnchors 가 모은다.
        vector<uint8>           listWorldContact;
        const IFracturePhysics* pPhysics = _groupBodies.findPhysics();
        if ( _anchorMode == FractureAnchorMode::World && pPhysics != nullptr )
        {
            const uint64 selfID = getOwnerObjectID();
            listWorldContact.assign( asset.getPieceCount(), 0 );
            for ( uint32 leaf = 0; leaf < asset.getPieceCount(); ++leaf )
            {
                listWorldContact[leaf] = pPhysics->overlapsStaticWorld( asset, leaf, pose._scale, pose._position, pose._rotation, selfID ) ? 1 : 0;
            }
        }
        FractureBaseComponentInternal::computeAnchors( asset, _anchorMode, _anchorTolerance, pose._scale, _listAnchorVolume, listWorldContact, outListAnchor );
    }

    void FractureBaseComponent::processPendingEvents( ScenePhysicsSubsystem& physics )
    {
        if ( hasPendingDamage() == false )
            return;
        // 백그라운드 워커가 없으면 미리 짓기가 끝나기를 기다려도 돌려 줄 스레드가 없다. 그 자리에서 모두 한다.
        FrameTimeBudget& budget     = FractureBaseComponentInternal::refillWarmBudget();
        const bool       bNoWorker  = FrameJob::isBackgroundAvailable() == false;
        const bool       bFinishNow = budget.isUnlimited() || physics.isSyncStepRequired() || bNoWorker;
        if ( bFinishNow == false )
        {
            if ( budget.isExhausted() || isReadyToFracture() == false )
                return;
        }
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply" );
        budget.start();
        // 넘긴 것이 남은 동안은 큐에서 꺼내지 않는다 — 꺼내면 큐의 상한(`kMaxPendingDamage`)이 쌓인 수를 막지 못한다.
        if ( _listDeferredDamage.empty() || bFinishNow )
        {
            vector<PendingDamage> listNew;
            (void)_pendingDamage.takeAll( listNew ); // 비었으면 넘긴 것만 적용한다
            _listDeferredDamage.insert( _listDeferredDamage.end(), std::make_move_iterator( listNew.begin() ), std::make_move_iterator( listNew.end() ) );
        }
        // shortcut: 넘긴 월드 피해는 적용하는 프레임의 자세로 옮긴다. 빨리 나는 파편의 맞은 자리가 그만큼 어긋나 보이면 쌓을 때의 그룹 자세를 함께 담는다.
        size_t appliedCount = 0;
        while ( appliedCount < _listDeferredDamage.size() )
        {
            applyPending( physics, _listDeferredDamage[appliedCount++] );
            if ( bFinishNow == false && budget.isExhausted() )
                break;
        }
        _listDeferredDamage.erase( _listDeferredDamage.begin(), _listDeferredDamage.begin() + static_cast<ptrdiff_t>( appliedCount ) );
        budget.stop();
    }

    void FractureBaseComponent::applyPending( ScenePhysicsSubsystem& physics, const PendingDamage& pending )
    {
        if ( pending._type == PendingDamage::Type::Snapshot )
        {
            applySnapshotNow( physics, pending._snapshotBytes );
            return;
        }
        if ( pending._type == PendingDamage::Type::Mesh )
        {
            applyMeshEvent( physics, pending._event, pending._bHasGroupPose == SW_TRUE ? &pending._groupPose : nullptr );
            return;
        }
        vector<DestructionDamageEvent> listEvent;
        convertWorldDamage( pending, listEvent );
        for ( const DestructionDamageEvent& event : listEvent )
        {
            applyMeshEvent( physics, event );
        }
    }

    bool FractureBaseComponent::isReadyToFracture() const
    {
        // 상태가 선 뒤 바뀐 배율은 보지 않는다 — 배율이 프레임마다 바뀌는 것은 새 껍질을 기다리다 영영 깨지지 않는다. 그런 것은 깨질 때 짓는다.
        return _bFractured == SW_TRUE || ( _groupBodies.isLeafShapesReady() && _renderUnits.isPieceMeshesReady() );
    }

    void FractureBaseComponent::convertWorldDamage( const PendingDamage& pending, vector<DestructionDamageEvent>& outListEvent ) const
    {
        const float3 worldPoint = getManagerWorldOrigin().toLocal( pending._absolutePoint );
        if ( _bFractured == SW_FALSE )
        {
            // 온전하다. 오브젝트의 현재 자세(움직이는 상자일 수 있다)로 옮긴다.
            const optional<ObjectPose> pose = readObjectPose();
            if ( pose.has_value() == false )
                return; // 배율 0 — 메시 공간으로 옮길 수 없다(`readWorldPose` 가 알렸다)
            const quaternion       inverseRotation = pose->_rotation.inverse();
            DestructionDamageEvent event           = pending._event;
            event._position                        = float3::transform( worldPoint - pose->_position, inverseRotation ) / pose->_scale;
            event._direction                       = float3::transform( pending._worldDirection, inverseRotation );
            event._radius                          = pending._event._radius / pose->_scale;
            if ( pending._type == PendingDamage::Type::WorldPoint && pending._event._type == DestructionDamageType::Impact )
                event._radius = getProfile()._impact._radius / pose->_scale;
            outListEvent.push_back( event );
            return;
        }
        if ( pending._type == PendingDamage::Type::WorldRadial )
        {
            _groupBodies.collectRadialEvents( _state, pending._event, worldPoint, outListEvent );
            return;
        }
        const optional<DestructionDamageEvent> event = _groupBodies.makePointEvent( _state, pending._event, worldPoint, pending._worldDirection, pending._hitBody );
        if ( event.has_value() )
            outListEvent.push_back( *event );
    }

    void FractureBaseComponent::applyMeshEvent( ScenePhysicsSubsystem& physics, const DestructionDamageEvent& event, const FractureGroupPose* pGroupPose )
    {
        // 맞은 떨어진 그룹: 보낸 쪽 자세가 왔으면 그 위치로 옮기고, 적용 직전 자세를 사건 기록에 함께 적는다(보낼 때 함께 간다).
        const optional<FractureGroupPose> eventPose = _groupBodies.syncHitGroup( event._groupID, pGroupPose, getManagerWorldOrigin() );
        DestructionChange                 change;
        // 흩기 시드는 상태의 사건 수다. 스냅샷을 받은 쪽은 기록이 짧아도 서버와 같은 번호가 된다.
        const uint32 eventIndex = _state.getEventCount();
        bool         bChanged   = false;
        {
            // 바깥 `fractureApply` 를 가르는 안쪽 구간 넷 가운데 첫째: 구조 풀이. 나머지는 `activate` · `GroupBodies::applyChange` 에 있다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.solve" );
            bChanged = _state.applyDamage( event, change );
        }
        if ( _state.getEventCount() == eventIndex )
            return;        // 상태가 거절했다(유한하지 않은 사건) — 번호가 없으니 기록하지 않는다
        if ( _bAuthority ) // 기록은 보내는 쪽(서버)만 읽는다
            _eventLog.record( event, eventPose );
        recordRecentStateHash();
        if ( bChanged == false )
            return;
        if ( _bFractured == SW_FALSE )
        {
            if ( change.hasGroupChange() == false || activate() == false )
                return;
        }
        // 붙어 있던 것이 갈라지거나 떨어졌으면 그 형태에 의존하는 쪽(내비메시)에 알린다.
        if ( _groupBodies.applyChange( makeSpawnContext( physics ), change, event, DestructionRandom::combineSeed( _seed, eventIndex ) ) )
            onAnchoredShapeChanged();
    }

    // --- 쪼갠 상태 -----------------------------------------------------------------------------------------------------------------

    bool FractureBaseComponent::activate()
    {
        GameObject&       owner    = getOwner();
        IFracturePhysics* pPhysics = _groupBodies.findPhysics();
        if ( pPhysics == nullptr )
            return false;
        const optional<ObjectPose> pose = readObjectPose();
        if ( pose.has_value() == false )
            return false; // 배율 0 — 조각 자리를 정할 수 없다(`readWorldPose` 가 알렸다)

        // 오브젝트의 온전한 메시와 강체를 넘겨받는다. 메시는 숨기고, 바디는 새 조각 바디와 겹치지 않게 지금 끄며, 컴포넌트도 끈다.
        MeshComponent* pMesh = owner.getComponent<MeshComponent>();
        if ( pMesh != nullptr && _intactMesh.isValid() == false )
        {
            _intactMesh = TComponentHandle<MeshComponent>{ pMesh };
            pMesh->setVisible( false );
        }
        float3 linearVelocity{};
        float3 angularVelocity{};
        if ( uses2DPhysics() )
        {
            RigidBody2DComponent* pBody = owner.getComponent<RigidBody2DComponent>();
            if ( pBody != nullptr )
            {
                linearVelocity  = float3::fromPlanar( pBody->getLinearVelocity() );
                angularVelocity = float3{ 0.0f, 0.0f, pBody->getAngularVelocity() };
                if ( pBody->getBodyHandle().isValid() )
                    pPhysics->setBodyEnabled( pBody->getBodyHandle(), false );
                pBody->setActive( false );
            }
        }
        else
        {
            RigidBodyComponent* pBody = owner.getComponent<RigidBodyComponent>();
            if ( pBody != nullptr )
            {
                linearVelocity  = pBody->getLinearVelocity();
                angularVelocity = pBody->getAngularVelocity();
                if ( pBody->getBodyHandle().isValid() )
                    pPhysics->setBodyEnabled( pBody->getBodyHandle(), false );
                pBody->setActive( false );
            }
        }
        _groupBodies.activate( *pose, linearVelocity, angularVelocity );

        // 배율이 상태를 시작할 때와 같으면 미리 지은 잎 셰이프를 그대로 쓴다. 남은 잎은 바디를 만들며 짓는다.
        _groupBodies.prepareLeafShapes( _pLeafShapeTable, _asset, getProfile(), pose->_scale );
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.renderUnits" ); // 처음 깨질 때 한 번 — 조각 렌더 단위 만들기(미루지 않는 실행은 미리 짓던 메시가 덜 끝났으면 기다림도 든다)
            _renderUnits.create( owner, resolveIntactMesh(), _interiorMaterialPath.empty() ? hashed_string{} : hashed_string( _interiorMaterialPath.c_str() ) );
        }
        _bFractured = SW_TRUE;
        return true;
    }

    FractureBaseComponent::GroupBodies::SpawnContext FractureBaseComponent::makeSpawnContext( ScenePhysicsSubsystem& physics ) const
    {
        return GroupBodies::SpawnContext{ _state, physics, _staticLayer, _chunkLayer, _debrisLayer, getOwnerObjectID() };
    }

    bool FractureBaseComponent::isLeafInAnchoredGroup( uint32 leaf ) const
    {
        const bool bNoFracturedLeaf = _bFractured == SW_FALSE || _asset == nullptr || leaf >= _asset->getPieceCount();
        if ( bNoFracturedLeaf )
            return false;
        const DestructionGroup* pGroup = _state.findGroup( _state.getGroupOfLeaf( leaf ) );
        return pGroup != nullptr && pGroup->_bAnchored == SW_TRUE;
    }

    float4x4 FractureBaseComponent::makeFracturedObjectMatrix() const
    {
        const ObjectPose& pose = _groupBodies.getObjectPose();
        return float4x4::makeTrs( pose._position, pose._rotation, float3{ pose._scale, pose._scale, pose._scale } );
    }

    MeshComponent* FractureBaseComponent::resolveIntactMesh() const
    {
        GameObjectManager* pManager = findMutableManager();
        return ( pManager != nullptr && _intactMesh.isValid() ) ? pManager->resolveComponent( _intactMesh ) : nullptr;
    }

    bool FractureBaseComponent::isReachedBy( const float3& worldCenter, float32 radius ) const
    {
        const optional<ObjectPose> pose = readObjectPose();
        if ( pose.has_value() == false )
            return false;
        if ( _asset == nullptr )
            return float3::getDistance( pose->_position, worldCenter ) <= radius;
        const float3  center      = ( _asset->_boundsMin + _asset->_boundsMax ) * 0.5f;
        const float32 boundRadius = float3::getDistance( _asset->_boundsMax, center ) * pose->_scale;
        const float3  worldBounds = pose->_position + float3::transform( center * pose->_scale, pose->_rotation );
        return float3::getDistance( worldBounds, worldCenter ) <= radius + boundRadius;
    }

    // --- 네트워크 ---------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::recordRecentStateHash()
    {
        // 권한 쪽은 기록하지 않는다(해시 계산도 하지 않는다).
        if ( _bAuthority )
            return;
        _networkSync.recordStateHash( _state.getEventCount(), _state.computeStateHash() );
    }

    bool FractureBaseComponent::tryGetRecentStateHash( uint32 eventCount, uint64& outHash ) const
    {
        return _networkSync.tryGetStateHash( eventCount, outHash );
    }

    bool FractureBaseComponent::hasPendingDamage() const
    {
        return _listDeferredDamage.empty() == false || _pendingDamage.isEmpty() == false;
    }

    WorldOrigin FractureBaseComponent::getManagerWorldOrigin() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr ? pManager->getWorldOrigin() : WorldOrigin{};
    }

    void FractureBaseComponent::collectGroupPoses( vector<FractureGroupPose>& outListPose ) const
    {
        _groupBodies.collectPoses( _state, getManagerWorldOrigin(), outListPose );
    }

    void FractureBaseComponent::makeNetworkSnapshot( vector<uint8>& outBytes ) const
    {
        vector<uint8> stateBytes;
        _state.writeSnapshot( stateBytes );
        vector<FractureGroupPose> listPose;
        collectGroupPoses( listPose );
        NetworkSync::writeSnapshot( stateBytes, listPose, outBytes );
    }

    void FractureBaseComponent::applyNetworkSnapshot( const uint8* pData, size_t size )
    {
        if ( pData == nullptr || size == 0 )
            return;
        if ( size > NetworkSync::kMaxSnapshotBytes )
        {
            SW_LOG_WARNING_ONCE_ID( "FractureComponent.SnapshotTooLarge", "'%#': fracture snapshot of %# bytes is over the %# byte limit - dropped", getOwnerName().c_str(),
                                    size, NetworkSync::kMaxSnapshotBytes );
            return;
        }
        PendingDamage pending;
        pending._type = PendingDamage::Type::Snapshot;
        pending._snapshotBytes.assign( pData, pData + size );
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::queuePending( PendingDamage&& pending )
    {
        if ( _pendingDamage.tryPush( std::move( pending ) ) )
            return;
        SW_LOG_WARNING_ONCE_ID( "FractureComponent.PendingDamageFull", "'%#': %# fracture events are already waiting for the physics frame - the new one is dropped",
                                getOwnerName().c_str(), NetworkSync::kMaxPendingDamage );
    }

    void FractureBaseComponent::serializeState( StateIO& io )
    {
        io.header( FractureBaseComponentInternal::kStateFormat );
        vector<uint8> bytes;
        if ( io.isWriting() )
        {
            // 읽고 아직 적용하지 않은 동안은 그 바이트가 곧 상태다. 지금 구조를 쓰면 세이브를 온전한 벽으로 덮는다.
            if ( _restoredSnapshotBytes.empty() == false )
                bytes = _restoredSnapshotBytes;
            else if ( _bStateReady == SW_TRUE && _state.getEventCount() > 0 )
                makeNetworkSnapshot( bytes );
        }
        io.value( bytes );
        if ( io.isReading() )
        {
            io.end();
            if ( io.isOk() && bytes.empty() == false )
            {
                applyNetworkSnapshot( bytes.data(), bytes.size() );
                _restoredSnapshotBytes = std::move( bytes );
            }
        }
    }

    void FractureBaseComponent::driveGroup( uint32 groupID, const float3& absoluteCenter, const quaternion& rotation )
    {
        FractureGroupPose target;
        target._groupID  = groupID;
        target._center   = absoluteCenter;
        target._rotation = rotation;
        if ( _networkSync.queueDriveTarget( target ) )
            return;
        SW_LOG_WARNING_ONCE_ID( "FractureComponent.DriveTargetsFull", "'%#': %# group pose targets are already waiting for the physics frame - group %# is dropped",
                                getOwnerName().c_str(), NetworkSync::kMaxDriveTargets, groupID );
    }

    void FractureBaseComponent::applySnapshotNow( ScenePhysicsSubsystem& physics, const vector<uint8>& bytes )
    {
        _restoredSnapshotBytes.clear(); // 이 뒤로는 구조 상태가 곧 상태다(맞지 않는 바이트는 아래가 알리고 버린다)
        const utf8*               pOwnerName = getOwnerName().c_str();
        vector<uint8>             stateBytes;
        vector<FractureGroupPose> listPose;
        const ReadResult          result = NetworkSync::readSnapshot( bytes, stateBytes, listPose );
        // 확인 순서는 머리 · 상태 바이트 → 그래프에 맞는지 → 그룹 자세다. 앞의 것이 실패하면 그 오류만 남긴다(상태 바이트가 비었으면 앞에서 졌다).
        if ( result != ReadResult::Read && stateBytes.empty() )
        {
            SW_LOG_ERROR_ID( "FractureComponent.DestructionSnapshotTruncated", "'%#': destruction snapshot has a wrong magic or a truncated state", pOwnerName );
            return;
        }
        DestructionState trial = _state;
        if ( trial.readSnapshot( stateBytes.data(), stateBytes.size() ) == false )
        {
            SW_LOG_ERROR_ID( "FractureComponent.DestructionSnapshotDoesNot", "'%#': destruction snapshot does not fit this fracture", pOwnerName );
            return;
        }
        if ( result != ReadResult::Read )
        {
            SW_LOG_ERROR_ID( "FractureComponent.DestructionSnapshotPosesInvalid",
                             "'%#': destruction snapshot poses are truncated or have a group rotation that is not a unit quaternion - the snapshot is not applied", pOwnerName );
            return;
        }
        _state = std::move( trial );
        _eventLog.restart( _state.getEventCount() );
        recordRecentStateHash();

        // 아직 온전하고 스냅샷도 한 덩어리 그대로면 바디나 렌더링을 바꿀 것이 없다(변형만 쌓였다).
        const vector<DestructionGroup>& listGroup = _state.getGroups();
        const bool                      bIntact   = listGroup.size() == 1 && listGroup[0]._id == 1;
        if ( bIntact && _bFractured == SW_FALSE )
            return;
        if ( _bFractured == SW_FALSE && activate() == false )
            return;
        _groupBodies.restore( makeSpawnContext( physics ), listPose, getManagerWorldOrigin(), _bAuthority == false ); // `readSnapshot` 이 번호 오름차순을 보장한다
        onAnchoredShapeChanged();                                                                                     // 사건 없이 상태가 통째로 바뀌었다 — 붙은 조각이 달라졌을 수 있다
    }

    void FractureBaseComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&FractureBaseComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&FractureBaseComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&FractureBaseComponent::onPostPhysicsStep>( manager, FixedStepGroup::PostStep );
        registerFixedStep<&FractureBaseComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
        _pLeafShapeTable       = &manager.getSubsystem<FractureLeafShapeCacheSubsystem>();
        _collisionSubscription = GameObjectEvents::listen<&FractureBaseComponent::handleCollisionBegin>( *this, &GameObjectEvents::_collisionBegin );
    }

    void FractureBaseComponent::onWorldOriginShifted( const float3& delta )
    {
        _groupBodies.applyWorldOffset( delta );
    }

    void FractureBaseComponent::onUnregister( GameObjectManager& manager )
    {
        PhysicsComponent::onUnregister( manager );
        _pLeafShapeTable = nullptr;
    }

    SW_COMPONENT_STATE_CODEC( FractureBaseComponent )
} // namespace sw
