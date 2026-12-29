#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Destruction/DestructionRandom.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Destruction/Fracture/FractureLeafShapeCacheSubsystem.h"
#include "Engine/World/Destruction/Fracture/FractureRenderUnits.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    /** @brief 성능 예산이라 배포본도 바꾼다 — 언리얼 Chaos 의 파괴 예산(`p.Chaos.*` 콘솔 변수)과 같은 자리다. */
    SW_GLOBAL_VARIABLE( int32, gv_fractureShapeWarmMicroseconds, 500, "파괴 잎 셰이프를 온전한 동안 미리 짓는 시간(us, 스레드마다 4 ms 창마다). 0 이하=처음 깨질 때 모두" );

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
        FractureLeafShapeManager* findLeafShapes() const { return _leafShapes.get(); }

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

    protected:
        shared_ptr<FractureLeafShapeManager> _leafShapes; ///< 같은 에셋의 파괴물과 나눠 쓰는 잎 셰이프
    };

    namespace
    {
        /** @brief 잎 셰이프 미리 짓기가 이 스레드에서 쓰는 창 예산이다. 파괴물이 모두 나눠 써, 파괴물이 많아도 한 창에 예산만큼만 쓴다. */
        thread_local WindowedTimeBudget t_leafWarmBudget;

        struct FractureBaseComponentInternal
        {
            static constexpr float32 kAxisCount3D           = 3.0f;  ///< 세 축 배율의 평균
            static constexpr float32 kLeafHullInset         = 0.01f; ///< 잎 셰이프를 안으로 들여 이웃 조각과 겹치지 않게 한다
            static constexpr float32 kMinPushSquared        = 1.0e-8f;
            static constexpr float32 kPushJitter            = 0.25f; ///< 흩는 방향을 조금 비튼다
            static constexpr float32 kRotationChangeEpsilon = 1.0e-7f;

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

            static constexpr uint32   kBakeAfterStillFrames = 30;
            static constexpr Duration kSpawnGraceTime       = Duration::fromMilliseconds( 300 ); ///< 갓 생성된 조각끼리의 충돌을 피해로 보지 않는 시간(초)이다.
            /// 미리 짓기 예산을 다시 채우는 창이다. 한 프레임(60 Hz 16.7 ms · 240 Hz 4.2 ms)보다 짧아 보통 프레임마다 채워지고, 아주 빠른 프레임에서는 몇 프레임에 한 번이 된다.
            static constexpr Duration kLeafWarmInterval = Duration::fromMilliseconds( 4 );

            /**
             * @brief 온전한 동안 잎 셰이프를 예산 안에서 미리 짓습니다. 다 짓지 못한 잎은 처음 깨질 때 바디를 만들며 짓습니다.
             * @details 상태를 시작할 때 한꺼번에 지으면 첫 프레임이 파괴물 수에 비례해 길어지고(쇼케이스 잎 312 개 ~20 ms),
             *          깨질 때까지 미루기만 하면 그 비용이 깨지는 프레임으로 옮겨 간다. 그 사이의 온전한 프레임에 나눠 짓는다.
             */
            static void warmLeafShapes( FractureLeafShapeManager& leafShapes )
            {
                const int32 budgetMicroseconds = gv_fractureShapeWarmMicroseconds;
                if ( budgetMicroseconds <= 0 || leafShapes.getPendingCount() == 0 )
                    return;
                // 결정적 실행이면 예산이 무제한이라 창과 무관하게 다 짓는다(정책이 창 안에서 켜져도 `refill` 이 다시 채운다).
                FrameTimeBudget& budget = t_leafWarmBudget.refill( kLeafWarmInterval, Duration::fromMicroseconds( budgetMicroseconds ) );
                if ( budget.isExhausted() )
                    return;
                SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureWarm" );
                budget.start();
                const uint32 createdCount = leafShapes.warm( budget );
                budget.stop();
                SW_PROFILE_COUNT( "GT.Scene.tick.physics.fractureWarmShapes", createdCount );
            }

            static float32 getAngleZ( const quaternion& rotation )
            {
                const float3 axis = rotation.getRightVector();
                return MathUtil::atan2( axis._y, axis._x );
            }

            static quaternion makeRotationZ( float32 angle ) { return quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, angle ); }

            /** @brief 역회전을 반환합니다. const 로 불러 값을 받으며, 제자리에서 뒤집지 않습니다. */
            static quaternion inverse( const quaternion& rotation ) { return rotation.inverse(); }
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

            /** @brief 앵커 World 판정에 쓸 잎 껍질입니다(조금 줄여 맞닿은 면은 닿지 않게). */
            static PhysicsShapeDesc3D makeQueryShape( const FractureAsset& asset, uint32 leaf, float32 scale )
            {
                PhysicsShapeDesc3D shape;
                shape._type = PhysicsShapeType3D::ConvexHull;
                FractureLeafShapeManager::makeLeafHull( asset, leaf, scale, -FractureBaseComponentInternal::kLeafHullInset, shape._listPoint );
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

            static PhysicsShapeDesc2D makeQueryShape( const FractureAsset& asset, uint32 leaf, float32 scale )
            {
                vector<float3> listPoint;
                FractureLeafShapeManager::makeLeafHull( asset, leaf, scale, -FractureBaseComponentInternal::kLeafHullInset, listPoint );
                PhysicsShapeDesc2D shape;
                shape._type = PhysicsShapeType2D::Polygon;
                FractureLeafShapeManager::makeConvexPolygon( listPoint, PhysicsShapeDesc2D::kMaxPolygonPointCount, shape._listPoint );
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

        private:
            Scene&  _scene;
            float32 _depth; ///< 2D 바디의 깊이(Z) — 3D 는 쓰지 않는다
        };

        using FracturePhysics3D = FracturePhysics<PhysicsDimension3D, FracturePhysicsAxes3D>;
        using FracturePhysics2D = FracturePhysics<PhysicsDimension2D, FracturePhysicsAxes2D>;
    } // namespace

    FractureBaseComponent::FractureBaseComponent( GameObject& owner )
        : PhysicsComponent( owner, PhysicsComponentPhase::Body )
        , _bAuthority{ SW_TRUE }
        , _asset{}
        , _physics{}
        , _pLeafShapeTable{ nullptr }
        , _pProfile{}
        , _state{}
        , _eventLog{}
        , _listEventGroupPose{}
        , _networkSync{}
        , _restoredSnapshotBytes{}
        , _pendingDamage{ FractureNetworkSync::kMaxPendingDamage }
        , _listLeafStaticBody{}
        , _listRuntime{}
        , _listPiecePose{}
        , _listRuntimeOfLeaf{}
        , _renderUnits{}
        , _intactMesh{}
        , _intactBody{}
        , _objectPosition{}
        , _objectRotation{}
        , _intactLinearVelocity{}
        , _intactAngularVelocity{}
        , _objectScale{ 1.0f }
        , _leafShapeScale{ 0.0f }
        , _frameSimulatedTime{ 0.0f }
        , _nextSpawnOrder{ 0 }
        , _debrisOwner{ DebrisOwnerID::None }
        , _stillFrameCount{ 0 }
        , _profileReload{}
        , _bStateReady{ SW_FALSE }
        , _bFractured{ SW_FALSE }
        , _bPoseDirty{ SW_FALSE }
        , _bFractureMissing{ SW_FALSE }
    {
    }

    FractureBaseComponent::~FractureBaseComponent()
    {
        releaseAllBodies();
    }

    void FractureBaseComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        _eventLog._seed = _seed;
    }

    bool FractureBaseComponent::readObjectPose( float3& outPosition, quaternion& outRotation, float32& outScale ) const
    {
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            pScene = this;
        float3 scale{};
        if ( PhysicsComponent::readWorldPose( *pScene, outPosition, outRotation, scale ) == false )
            return false;
        // 크기는 절댓값의 평균이다 — 거울(X 음수)을 그대로 더하면 2D 에서 0 이 된다(예전에는 그것을 1 로 덮었다).
        const float3 absScale{ MathUtil::abs( scale._x ), MathUtil::abs( scale._y ), MathUtil::abs( scale._z ) };
        outScale = uses2DPhysics() ? ( absScale._x + absScale._y ) * 0.5f : ( absScale._x + absScale._y + absScale._z ) / FractureBaseComponentInternal::kAxisCount3D;
        return true;
    }

    // --- 피해 받기 -------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::applyDamage( const DestructionDamageEvent& event )
    {
        FracturePendingDamage pending;
        pending._type  = FracturePendingDamage::Type::Mesh;
        pending._event = event;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::applyPointDamageAtWorld( const float3& worldPoint, const float3& worldDirection, float32 strain, float32 impulse, PhysicsBodyHandle hitBody )
    {
        FracturePendingDamage pending;
        pending._type           = FracturePendingDamage::Type::WorldPoint;
        pending._worldPoint     = worldPoint;
        pending._worldDirection = worldDirection;
        pending._hitBody        = hitBody;
        pending._event._strain  = strain;
        pending._event._impulse = impulse;
        pending._event._type    = DestructionDamageType::Point;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::applyDamage( const DestructionDamageEvent& event, const FractureGroupPose& groupPose )
    {
        FracturePendingDamage pending;
        pending._type          = FracturePendingDamage::Type::Mesh;
        pending._event         = event;
        pending._groupPose     = groupPose;
        pending._bHasGroupPose = SW_TRUE;
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::applyRadialDamageAtWorld( const float3& worldCenter, float32 radius, float32 strain, float32 impulse )
    {
        FracturePendingDamage pending;
        pending._type           = FracturePendingDamage::Type::WorldRadial;
        pending._worldPoint     = worldCenter;
        pending._event._radius  = radius;
        pending._event._strain  = strain;
        pending._event._impulse = impulse;
        pending._event._type    = DestructionDamageType::Radial;
        queuePending( std::move( pending ) );
    }

    bool FractureBaseComponent::applyRaycastDamage( GameObjectManager& manager, const float3& origin, const float3& direction, float32 maxDistance, float32 strain,
                                                    float32 impulse, float3* pOutPoint )
    {
        IPhysicsScene3D* pScene = manager.getSubsystem<sw::ScenePhysicsSubsystem>().findScene3D();
        if ( pScene == nullptr )
            return false;
        PhysicsCastHit3D hit;
        if ( pScene->raycast( origin, direction.normalized(), maxDistance, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) == false ) // 앞에 선 것이 무엇이든 피해를 막는다
            return false;
        GameObject*            pObject   = manager.findGameObjectByID( hit._userData );
        FractureBaseComponent* pFracture = pObject != nullptr ? pObject->getComponent<FractureBaseComponent>() : nullptr;
        if ( pFracture == nullptr )
            return false;
        if ( pOutPoint != nullptr )
            *pOutPoint = hit._point;
        pFracture->applyPointDamageAtWorld( hit._point, direction.normalized(), strain, impulse, hit._body );
        return true;
    }

    void FractureBaseComponent::handleCollisionBegin( const CollisionInfo& collision )
    {
        const bool bIgnoreCollision = _bAuthority == false || _bStateReady == SW_FALSE || collision._impulse <= getProfile()._impact._minImpulse;
        if ( bIgnoreCollision )
            return;
        // 갓 갈라진 조각끼리는 맞닿은 채 생성된다. 그 밀어냄은 피해가 아니다(같은 오브젝트 조각끼리, 생성 후 kSpawnGraceTime 안).
        if ( collision._pOther == &getOwner() )
        {
            const optional<uint32>    selfGroup    = findGroupOfBody( collision._selfBody );
            const optional<uint32>    otherGroup   = findGroupOfBody( collision._otherBody );
            const FractureGroupState* pSelf        = selfGroup.has_value() ? findRuntime( *selfGroup ) : nullptr;
            const FractureGroupState* pOther       = otherGroup.has_value() ? findRuntime( *otherGroup ) : nullptr;
            const float32             graceSeconds = FractureBaseComponentInternal::kSpawnGraceTime.toSecondsFloat32(); // 조각 나이 _age 가 float 누적기라 견주는 자리에서 한 번 되돌린다
            const bool                bYoungSelf   = pSelf != nullptr && pSelf->_bAnchored == SW_FALSE && pSelf->_age < graceSeconds;
            const bool                bYoungOther  = pOther != nullptr && pOther->_bAnchored == SW_FALSE && pOther->_age < graceSeconds;
            if ( bYoungSelf || bYoungOther )
                return;
        }
        FracturePendingDamage pending;
        pending._type           = FracturePendingDamage::Type::WorldPoint;
        pending._worldPoint     = collision._point;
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
        _frameSimulatedTime            = 0.0f;
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        if ( _physics == nullptr )
        {
            if ( uses2DPhysics() )
            {
                IPhysicsScene2D* pScene = physics.getScene2D();
                if ( pScene != nullptr )
                    _physics = make_unique<FracturePhysics2D>( *pScene );
            }
            else
            {
                IPhysicsScene3D* pScene = physics.getScene3D();
                if ( pScene != nullptr )
                    _physics = make_unique<FracturePhysics3D>( *pScene );
            }
            if ( _physics == nullptr )
                return;
        }
        // 온전한 동안 데이터가 다시 읽혔으면(핫 리로드) 상태를 다시 시작한다. 쪼갠 뒤에는 현재 조각을 유지한다.
        const bool bDataStale        = isFractureStale() || isProfileStale();
        const bool bIntactStateStale = _bStateReady == SW_TRUE && _bFractured == SW_FALSE && bDataStale;
        if ( bIntactStateStale )
            _bStateReady = SW_FALSE;
        if ( _bFractureMissing == SW_TRUE && bDataStale == false )
            return;
        if ( _bStateReady == SW_FALSE && initializeState() == false )
            return;
        processPendingEvents( physics );
        applyDriveTargets();
        FractureLeafShapeManager* pLeafShapes = _physics->findLeafShapes();
        if ( _bFractured == SW_FALSE && pLeafShapes != nullptr )
            FractureBaseComponentInternal::warmLeafShapes( *pLeafShapes );
    }

    void FractureBaseComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        const float32 fixedDeltaTime = context.getFixedDeltaTime().count();
        if ( _physics == nullptr )
            return;
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            if ( runtime._bDriven == SW_TRUE && runtime._body.isValid() )
                _physics->moveKinematic( runtime._body, runtime._drivePosition, runtime._driveRotation, fixedDeltaTime );
        }
    }

    void FractureBaseComponent::onPostPhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        _frameSimulatedTime += physics.getStepTimer().getStep().count();
    }

    void FractureBaseComponent::onPhysicsFrameEnd( const FixedStepContext& /*context*/ )
    {
        // 보간하지 않는다 — 조각 자세는 모은 시뮬레이션 시간으로 쓴다(`updateGroups`)
        if ( _bFractured == SW_FALSE || _physics == nullptr )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fracturePose" ); // 처리 시간은 계측이 잰다(런타임 칸으로 재지 않는다)
        const bool bMoved  = updateGroups( _frameSimulatedTime );
        bool       bFading = false;
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            bFading = bFading || runtime._bFading == SW_TRUE;
        }
        if ( bMoved || _bPoseDirty == SW_TRUE )
        {
            if ( _renderUnits.isBaked() )
                setBaked( false );
            writePiecePoses();
            _stillFrameCount = 0;
            _bPoseDirty      = SW_FALSE;
        }
        else
        {
            const bool bStillLongEnough = bFading == false && _renderUnits.isBaked() == false && ++_stillFrameCount >= FractureBaseComponentInternal::kBakeAfterStillFrames;
            if ( bStillLongEnough )
                setBaked( true );
        }
    }

    void FractureBaseComponent::releasePhysics( ScenePhysicsSubsystem& /*physics*/ )
    {
        releaseAllBodies();
    }

    void FractureBaseComponent::releaseAllBodies()
    {
        if ( _physics == nullptr )
            return;
        vector<PhysicsBodyHandle> listDestroy;
        for ( FractureGroupState& runtime : _listRuntime )
        {
            releaseGroupRuntime( runtime, listDestroy );
        }
        for ( PhysicsBodyHandle& body : _listLeafStaticBody )
        {
            if ( body.isValid() )
                listDestroy.push_back( body );
            body = PhysicsBodyHandle{};
        }
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        // 장부의 이 주인 몫을 한 번에 내린다(씬이 이미 없으면 장부도 없다).
        ScenePhysicsSubsystem* pScene = findScenePhysics();
        if ( pScene != nullptr && _debrisOwner != DebrisOwnerID::None )
            pScene->getDebrisBudget().removeOwner( _debrisOwner );
        _debrisOwner = DebrisOwnerID::None;
        _physics->releaseLeafShapes();
        _physics.reset();
        _leafShapeScale = 0.0f;
    }

    // --- 상태 -------------------------------------------------------------------------------------------------------------------

    bool FractureBaseComponent::initializeState()
    {
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureState" );
        _profileReload.markSeen(); // 데이터를 받지 못해도 세대를 적는다 — 세대가 바뀔 때까지 다시 묻지 않는다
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
        float3     position{};
        quaternion rotation{};
        float32    scale = 0.0f;
        if ( readObjectPose( position, rotation, scale ) == false )
            return false; // 배율 0 — 조각 크기를 정할 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 다시 세운다
        vector<uint8> listAnchor;
        computeAnchors( position, rotation, scale, listAnchor );
        _state.initialize( _asset->_graph, *_pProfile, PhysicsSubsystem::getConfiguredGravityMagnitude(), listAnchor );
        _listPiecePose.assign( _asset->getPieceCount(), BoneTransform{} );
        for ( uint32 leaf = 0; leaf < _asset->getPieceCount(); ++leaf )
        {
            _listPiecePose[leaf] = FractureRenderUnits::makeBoneTransform( _asset->_graph._listNode[leaf]._centroid, quaternion::Identity, float3{}, 1.0f );
        }
        _listLeafStaticBody.assign( _asset->getPieceCount(), PhysicsBodyHandle{} );
        // 다시 시작한 상태는 사건 0 번부터다 — 앞 상태의 기록이 남으면 사건 번호가 어긋난다.
        _eventLog._listEvent.clear();
        _eventLog._firstEvent = 0;
        _eventLog._seed       = _seed;
        _listEventGroupPose.clear();
        _bStateReady    = SW_TRUE;
        _leafShapeScale = 0.0f;
        prepareLeafShapes( scale );
        return true;
    }

    void FractureBaseComponent::computeAnchors( const float3& position, const quaternion& rotation, float32 scale, vector<uint8>& outListAnchor ) const
    {
        const FractureAsset& asset = *_asset;
        // World 모드의 "정적 월드에 닿았나" 는 물리 질의라 여기서 잎마다 묻는다. 판정은 FractureBaseComponentInternal::computeAnchors 가 모은다.
        vector<uint8> listWorldContact;
        if ( _anchorMode == FractureAnchorMode::World && _physics != nullptr )
        {
            const uint64 selfID = getOwnerObjectID();
            listWorldContact.assign( asset.getPieceCount(), 0 );
            for ( uint32 leaf = 0; leaf < asset.getPieceCount(); ++leaf )
            {
                listWorldContact[leaf] = _physics->overlapsStaticWorld( asset, leaf, scale, position, rotation, selfID ) ? 1 : 0;
            }
        }
        FractureBaseComponentInternal::computeAnchors( asset, _anchorMode, _anchorTolerance, scale, _listAnchorVolume, listWorldContact, outListAnchor );
    }

    void FractureBaseComponent::processPendingEvents( ScenePhysicsSubsystem& physics )
    {
        vector<FracturePendingDamage> listPending;
        if ( _pendingDamage.takeAll( listPending ) == false )
            return;
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply" );
        vector<DestructionDamageEvent> listEvent;
        for ( const FracturePendingDamage& pending : listPending )
        {
            listEvent.clear();
            if ( pending._type == FracturePendingDamage::Type::Snapshot )
            {
                applySnapshotNow( physics, pending._snapshotBytes );
                continue;
            }
            if ( pending._type == FracturePendingDamage::Type::Mesh )
            {
                applyMeshEvent( physics, pending._event, pending._bHasGroupPose == SW_TRUE ? &pending._groupPose : nullptr );
                continue;
            }
            convertWorldDamage( pending, listEvent );
            for ( const DestructionDamageEvent& event : listEvent )
            {
                applyMeshEvent( physics, event );
            }
        }
    }

    float3 FractureBaseComponent::toMeshSpace( const FractureGroupState& runtime, const float3& worldPoint ) const
    {
        return float3::transform( worldPoint - runtime._position, FractureBaseComponentInternal::inverse( runtime._rotation ) ) / _objectScale;
    }

    void FractureBaseComponent::convertWorldDamage( const FracturePendingDamage& pending, vector<DestructionDamageEvent>& outListEvent ) const
    {
        if ( _bFractured == SW_FALSE )
        {
            // 온전하다. 오브젝트의 현재 자세(움직이는 상자일 수 있다)로 옮긴다.
            float3     position{};
            quaternion rotation{};
            float32    scale = 0.0f;
            if ( readObjectPose( position, rotation, scale ) == false )
                return; // 배율 0 — 메시 공간으로 옮길 수 없다(`readWorldPose` 가 알렸다)
            DestructionDamageEvent event = pending._event;
            event._position              = float3::transform( pending._worldPoint - position, FractureBaseComponentInternal::inverse( rotation ) ) / scale;
            event._direction             = float3::transform( pending._worldDirection, FractureBaseComponentInternal::inverse( rotation ) );
            event._radius                = pending._event._radius / scale;
            if ( pending._type == FracturePendingDamage::Type::WorldPoint && pending._event._type == DestructionDamageType::Impact )
                event._radius = getProfile()._impact._radius / scale;
            outListEvent.push_back( event );
            return;
        }
        if ( pending._type == FracturePendingDamage::Type::WorldPoint )
        {
            const optional<uint32>    groupID  = findGroupOfBody( pending._hitBody );
            const FractureGroupState* pRuntime = groupID.has_value() ? findRuntime( *groupID ) : nullptr;
            if ( pRuntime == nullptr )
            {
                // 바디를 모르면(이미 빠진 파편이거나 광선이 아닌 요청) 붙은 구조를 기준으로 한다.
                pRuntime = VectorUtil::findIf( _listRuntime, []( const FractureGroupState& runtime )
                { return runtime._bAnchored == SW_TRUE; } );
            }
            if ( pRuntime == nullptr )
                return;
            DestructionDamageEvent event = pending._event;
            event._position              = toMeshSpace( *pRuntime, pending._worldPoint );
            event._direction             = float3::transform( pending._worldDirection, FractureBaseComponentInternal::inverse( pRuntime->_rotation ) );
            event._groupID               = pRuntime->_groupID;
            event._radius                = pending._event._type == DestructionDamageType::Impact ? getProfile()._impact._radius / _objectScale : pending._event._radius / _objectScale;
            outListEvent.push_back( event );
            return;
        }
        // 폭발: 반경 안의 그룹마다 그 그룹의 자세로 사건을 하나 만든다. 떨어진 덩어리는 현재 위치에서 맞는다.
        for ( const FractureGroupState& runtime : _listRuntime ) // 잎은 그룹 하나에만 들어 폭발 하나가 보는 잎은 모두 합쳐 잎 수다
        {
            if ( runtime._bGone == SW_TRUE )
                continue;
            const DestructionGroup* pGroup = _state.findGroup( runtime._groupID );
            if ( pGroup == nullptr )
                continue;
            const float3  center = toMeshSpace( runtime, pending._worldPoint );
            const float32 radius = pending._event._radius / _objectScale;
            bool          bReach = false;
            for ( const uint32 node : pGroup->_listNode )
            {
                const FractureNode& data = _asset->_graph._listNode[node];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd() && bReach == false; ++leaf )
                {
                    bReach = float3::getDistance( _asset->_graph._listNode[leaf]._centroid, center ) < radius;
                }
            }
            if ( bReach == false )
                continue;
            DestructionDamageEvent event = pending._event;
            event._position              = center;
            event._radius                = radius;
            event._groupID               = runtime._groupID;
            outListEvent.push_back( event );
        }
    }

    optional<FractureGroupPose> FractureBaseComponent::makeEventGroupPose( const FractureGroupState* pHit, const WorldOrigin& origin )
    {
        if ( pHit == nullptr || pHit->_bAnchored != SW_FALSE )
            return nullopt;
        FractureGroupPose pose;
        pose._groupID  = pHit->_groupID;
        pose._position = origin.toAbsolute( pHit->_position );
        pose._rotation = pHit->_rotation;
        pose._volume   = pHit->_volume;
        return pose;
    }

    void FractureBaseComponent::applyMeshEvent( ScenePhysicsSubsystem& physics, const DestructionDamageEvent& event, const FractureGroupPose* pGroupPose )
    {
        // 맞은 떨어진 그룹: 보낸 쪽 자세가 왔으면 그 위치로 옮기고, 적용 직전 자세를 사건 기록 옆에 적는다(보낼 때 함께 간다).
        FractureGroupState* pHit = event._groupID != 0 ? findRuntime( event._groupID ) : nullptr;
        if ( pHit != nullptr && pHit->_bAnchored == SW_FALSE )
        {
            if ( pGroupPose != nullptr && pGroupPose->_groupID == event._groupID )
            {
                pHit->_position = getManagerWorldOrigin().toLocal( pGroupPose->_position );
                pHit->_rotation = pGroupPose->_rotation;
                if ( pHit->_bDriven == SW_TRUE )
                {
                    pHit->_drivePosition = pHit->_position;
                    pHit->_driveRotation = pGroupPose->_rotation;
                }
                _bPoseDirty = SW_TRUE;
            }
        }
        const optional<FractureGroupPose> eventPose = makeEventGroupPose( pHit, getManagerWorldOrigin() ); // 적용 전 자세
        DestructionChange                 change;
        // 흩기 시드는 상태의 사건 수다. 스냅샷을 받은 쪽은 기록이 짧아도 서버와 같은 번호가 된다.
        const uint32 eventIndex = _state.getEventCount();
        bool         bChanged   = false;
        {
            // 바깥 `fractureApply`(fracture_warm 에서 깨지는 프레임 29.3 ms)를 가르는 안쪽 구간 넷 가운데 첫째: 구조 풀이. 나머지는 `activate` · `applyGroupChange` 에 있다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.solve" );
            bChanged = _state.applyDamage( event, change );
        }
        if ( _state.getEventCount() == eventIndex )
            return;        // 상태가 거절했다(유한하지 않은 사건) — 번호가 없으니 기록하지 않는다
        if ( _bAuthority ) // 기록은 보내는 쪽(서버)만 읽는다
            recordEvent( event, eventPose );
        recordRecentStateHash();
        if ( bChanged == false )
            return;
        if ( _bFractured == SW_FALSE )
        {
            if ( change.hasGroupChange() == false || activate( physics ) == false )
                return;
        }
        applyGroupChange( physics, change, &event, eventIndex );
    }

    void FractureBaseComponent::recordEvent( const DestructionDamageEvent& event, const optional<FractureGroupPose>& eventPose )
    {
        if ( _eventLog._listEvent.size() >= FractureNetworkSync::kMaxLoggedEvents )
        {
            constexpr size_t kDropCount = FractureNetworkSync::kMaxLoggedEvents / 2;
            _eventLog._listEvent.erase( _eventLog._listEvent.begin(), _eventLog._listEvent.begin() + kDropCount );
            _listEventGroupPose.erase( _listEventGroupPose.begin(), _listEventGroupPose.begin() + kDropCount );
            _eventLog._firstEvent += static_cast<uint32>( kDropCount );
        }
        _eventLog._listEvent.push_back( event );
        _listEventGroupPose.push_back( eventPose );
    }

    // --- 쪼갠 상태 -----------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::prepareLeafShapes( float32 scale )
    {
        const bool bLeafShapesCurrent = _physics == nullptr || _asset == nullptr || _pLeafShapeTable == nullptr || scale == _leafShapeScale;
        if ( bLeafShapesCurrent )
            return;
        _physics->acquireLeafShapes( *_pLeafShapeTable, _asset, scale, getProfile()._debris._hullShrink, getProfile()._root._physicsMaterial );
        _leafShapeScale = scale;
    }

    bool FractureBaseComponent::activate( ScenePhysicsSubsystem& /*physics*/ )
    {
        GameObject& owner = getOwner();
        if ( _physics == nullptr )
            return false;
        if ( readObjectPose( _objectPosition, _objectRotation, _objectScale ) == false )
            return false; // 배율 0 — 조각 자리를 정할 수 없다(`readWorldPose` 가 알렸다)

        // 오브젝트의 온전한 메시와 강체를 넘겨받는다. 메시는 숨기고, 바디는 새 조각 바디와 겹치지 않게 지금 끄며, 컴포넌트도 끈다.
        MeshComponent* pMesh = owner.getComponent<MeshComponent>();
        if ( pMesh != nullptr && _intactMesh.isValid() == false )
        {
            _intactMesh = TComponentHandle<MeshComponent>{ pMesh };
            pMesh->setVisible( false );
        }
        if ( uses2DPhysics() )
        {
            RigidBody2DComponent* pBody = owner.getComponent<RigidBody2DComponent>();
            if ( pBody != nullptr )
            {
                const float2 linear    = pBody->getLinearVelocity();
                _intactLinearVelocity  = float3::fromPlanar( linear );
                _intactAngularVelocity = float3{ 0.0f, 0.0f, pBody->getAngularVelocity() };
                _intactBody            = pBody->getHandle();
                if ( pBody->getBodyHandle().isValid() )
                    _physics->setBodyEnabled( pBody->getBodyHandle(), false );
                pBody->setActive( false );
            }
        }
        else
        {
            RigidBodyComponent* pBody = owner.getComponent<RigidBodyComponent>();
            if ( pBody != nullptr )
            {
                _intactLinearVelocity  = pBody->getLinearVelocity();
                _intactAngularVelocity = pBody->getAngularVelocity();
                _intactBody            = pBody->getHandle();
                if ( pBody->getBodyHandle().isValid() )
                    _physics->setBodyEnabled( pBody->getBodyHandle(), false );
                pBody->setActive( false );
            }
        }

        // 배율이 상태를 시작할 때와 같으면 미리 지은 잎 셰이프를 그대로 쓴다. 남은 잎은 바디를 만들며 짓는다.
        prepareLeafShapes( _objectScale );
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.renderUnits" ); // 처음 깨질 때 한 번 — 조각 렌더 단위 만들기
            _renderUnits.create( owner, *_asset, resolveIntactMesh(), _interiorMaterialPath.empty() ? hashed_string{} : hashed_string( _interiorMaterialPath.c_str() ) );
        }
        _bFractured = SW_TRUE;
        _bPoseDirty = SW_TRUE;
        return true;
    }

    void FractureBaseComponent::removeGroupRuntimes( const DestructionChange& change, vector<PhysicsBodyHandle>& outListDestroy, vector<FractureGroupState>& outListRemoved )
    {
        for ( const uint32 groupID : change._listRemovedGroup )
        {
            FractureGroupState* pRuntime = findRuntime( groupID );
            if ( pRuntime == nullptr )
                continue;
            outListRemoved.push_back( *pRuntime );
            releaseGroupRuntime( *pRuntime, outListDestroy );
            VectorUtil::removeAt( _listRuntime, static_cast<size_t>( pRuntime - _listRuntime.data() ) );
        }
    }

    void FractureBaseComponent::releaseGroupRuntime( FractureGroupState& inoutRuntime, vector<PhysicsBodyHandle>& outListDestroy )
    {
        if ( inoutRuntime._body.isValid() )
        {
            outListDestroy.push_back( inoutRuntime._body );
            removeDebrisBody( inoutRuntime._groupID );
            inoutRuntime._body = PhysicsBodyHandle{};
        }
        if ( inoutRuntime._shape.isValid() )
        {
            _physics->destroyShape( inoutRuntime._shape );
            inoutRuntime._shape = PhysicsShapeHandle{};
        }
    }

    float3 FractureBaseComponent::computeImpactVelocity( const DestructionGroup& group, const FractureGroupState& runtime, const DestructionDamageEvent& event, DestructionRandom& random ) const
    {
        float3        center{};
        const float32 groupMass = _state.computeGroupMass( group, center ); // 질량과 중심은 한 번 훑어 함께 나온다
        float3        push      = event._type == DestructionDamageType::Radial ? ( center - event._position ) : event._direction;
        if ( push.getLengthSquared() < FractureBaseComponentInternal::kMinPushSquared )
            push = float3{ 0.0f, 1.0f, 0.0f };
        push = push.normalized();
        // 같은 시드와 같은 사건이면 같은 흩기가 나온다. 보기 좋게 조금 비틀지만 상태에는 영향이 없다.
        push            = ( push + random.nextPointInUnitSphere() * FractureBaseComponentInternal::kPushJitter ).normalized();
        float32 falloff = 1.0f;
        if ( event._type == DestructionDamageType::Radial && event._radius > 0.0f )
            falloff = MathUtil::max( 0.0f, 1.0f - float3::getDistance( center, event._position ) / event._radius );
        const float32 mass = groupMass * computeVolumeScale();
        return float3::transform( push, runtime._rotation ) * ( event._impulse * falloff / MathUtil::max( mass, 1.0f ) );
    }

    float32 FractureBaseComponent::computeVolumeScale() const
    {
        const float32 area = _objectScale * _objectScale; // 2D 의 부피는 넓이다
        return uses2DPhysics() ? area : area * _objectScale;
    }

    void FractureBaseComponent::createGroupRuntime( const DestructionGroup& group, bool bFirst, const vector<FractureGroupState>& listRemoved, const DestructionDamageEvent* pEvent,
                                                    DestructionRandom& random )
    {
        FractureGroupState runtime;
        runtime._groupID       = group._id;
        runtime._position      = _objectPosition;
        runtime._rotation      = _objectRotation;
        float3 linearVelocity  = bFirst ? _intactLinearVelocity : float3{};
        float3 angularVelocity = bFirst ? _intactAngularVelocity : float3{};
        for ( const FractureGroupState& parent : listRemoved )
        {
            if ( parent._groupID != group._parentID )
                continue;
            runtime._position = parent._position;
            runtime._rotation = parent._rotation;
            if ( parent._body.isValid() )
            {
                // 부모 질량 중심의 속도 + 각속도 × (자식 질량 중심 - 부모 원점)이다. 떨어지던 덩어리가 갈라져도 같은 운동을 이어 간다.
                float3 parentLinear{};
                float3 parentAngular{};
                _physics->readVelocity( parent._body, parentLinear, parentAngular );
                float3 childCenter{};
                (void)_state.computeGroupMass( group, childCenter );
                const float3 offset = float3::transform( childCenter * _objectScale, parent._rotation );
                linearVelocity      = parentLinear + parentAngular.cross( offset );
                angularVelocity     = parentAngular;
            }
        }
        runtime._bAnchored = group._bAnchored;
        if ( runtime._bAnchored == SW_FALSE )
        {
            if ( pEvent != nullptr && pEvent->_impulse > 0.0f )
                linearVelocity += computeImpactVelocity( group, runtime, *pEvent, random );
            spawnGroup( runtime, group, linearVelocity, angularVelocity );
        }
        _listRuntime.push_back( runtime );
    }

    void FractureBaseComponent::applyGroupChange( ScenePhysicsSubsystem& /*physics*/, const DestructionChange& change, const DestructionDamageEvent* pEvent, uint32 eventIndex )
    {
        vector<PhysicsBodyHandle>  listDestroy;
        vector<FractureGroupState> listRemoved;
        // 갓 쪼갰으면 런타임이 아직 없다. 모든 그룹이 오브젝트 자세에서 새로 생성된다.
        const bool bFirst = _listRuntime.empty();
        removeGroupRuntimes( change, listDestroy, listRemoved );

        vector<uint32> listCreated;
        if ( bFirst )
        {
            for ( const DestructionGroup& group : _state.getGroups() )
            {
                listCreated.push_back( group._id );
            }
        }
        else
        {
            listCreated = change._listCreatedGroup;
        }

        DestructionRandom random{ DestructionRandom::combineSeed( _seed, eventIndex ) };
        {
            // 떨어진 그룹마다 바디를 하나씩 만든다(`createGroupBody` → `createBody`. 붙은 잎의 정적 바디만 `createBodies` 로 묶어 넣는다) — 그룹 수에 비례하는지 이 구간이 보인다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.groupBodies" );
            for ( const uint32 groupID : listCreated )
            {
                const DestructionGroup* pGroup = _state.findGroup( groupID );
                if ( pGroup == nullptr )
                    continue;
                createGroupRuntime( *pGroup, bFirst, listRemoved, pEvent, random );
            }
        }
        VectorUtil::sort( _listRuntime, []( const FractureGroupState& lhs, const FractureGroupState& rhs )
        { return lhs._groupID < rhs._groupID; } );
        SW_PROFILE_SCOPE( "GT.Scene.tick.physics.fractureApply.staticBodies" ); // 아래 정적 바디 맞추기 · 바디 지우기 · 잎 표 · 붙은 형태 알림(내비메시)까지
        syncStaticBodies( listDestroy );
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        rebuildLeafRuntimeMap();
        _bPoseDirty = SW_TRUE;
        // 붙어 있던 것이 갈라지거나 떨어졌으면 그 형태에 의존하는 쪽(내비메시)에 알린다. 떨어진 덩어리끼리의 갈라짐은 알리지 않는다.
        bool bAnchoredChanged = bFirst;
        for ( const FractureGroupState& removed : listRemoved )
        {
            bAnchoredChanged = bAnchoredChanged || removed._bAnchored == SW_TRUE;
        }
        for ( const uint32 groupID : listCreated )
        {
            const DestructionGroup* pGroup = _state.findGroup( groupID );
            bAnchoredChanged               = bAnchoredChanged || ( pGroup != nullptr && pGroup->_bAnchored == SW_TRUE );
        }
        if ( bAnchoredChanged )
            onAnchoredShapeChanged();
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
        return float4x4::makeTrs( _objectPosition, _objectRotation, float3{ _objectScale, _objectScale, _objectScale } );
    }

    void FractureBaseComponent::spawnGroup( FractureGroupState& inoutRuntime, const DestructionGroup& group, const float3& linearVelocity, const float3& angularVelocity )
    {
        const float32  volumeScale = computeVolumeScale();
        vector<uint32> listLeaf;
        float32        volume = 0.0f;
        for ( const uint32 node : group._listNode )
        {
            const FractureNode& data = _asset->_graph._listNode[node];
            volume += data._volume;
            for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
            {
                listLeaf.push_back( leaf );
            }
        }
        inoutRuntime._volume                = volume * volumeScale;
        inoutRuntime._spawnOrder            = _nextSpawnOrder++;
        const bool                   bChunk = inoutRuntime._volume >= getProfile()._debris._keepCollisionVolume;
        const ScenePhysicsSubsystem* pScene = findScenePhysics();
        const optional<uint8>        layer  = pScene != nullptr ? pScene->resolveLayer( bChunk ? _chunkLayer : _debrisLayer ) : optional<uint8>{};
        if ( layer.has_value() == false )
            return; // 씬 물리가 없거나 프로필을 못 풀었다 — 조각 바디 없이 남는다(바디 생성 실패와 같은 길, `resolveLayer` 가 알렸다)
        inoutRuntime._layer = *layer;
        inoutRuntime._body  = _physics->createGroupBody( listLeaf, inoutRuntime._position, inoutRuntime._rotation, inoutRuntime._volume * getProfile()._root._density, linearVelocity,
                                                         angularVelocity, *layer, getOwnerObjectID(), inoutRuntime._shape );
        if ( inoutRuntime._body.isValid() )
            addDebrisBody( inoutRuntime._groupID, bChunk );
    }

    void FractureBaseComponent::syncStaticBodies( vector<PhysicsBodyHandle>& inoutListDestroy )
    {
        vector<uint32> listCreate;
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listLeafStaticBody.size() ); ++leaf )
        {
            const DestructionGroup* pGroup     = _state.findGroup( _state.getGroupOfLeaf( leaf ) );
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
        const ScenePhysicsSubsystem* pScene = findScenePhysics();
        const optional<uint8>        layer  = pScene != nullptr ? pScene->resolveLayer( _staticLayer ) : optional<uint8>{};
        if ( layer.has_value() == false )
            return; // 앵커 잎이 정적 바디 없이 남는다 — 다음 동기화가 다시 본다(`resolveLayer` 가 알렸다)
        vector<PhysicsBodyHandle> listBody;
        _physics->createStaticLeafBodies( listCreate, _objectPosition, _objectRotation, *layer, getOwnerObjectID(), listBody );
        for ( size_t index = 0; index < listCreate.size() && index < listBody.size(); ++index )
        {
            _listLeafStaticBody[listCreate[index]] = listBody[index];
        }
    }

    void FractureBaseComponent::rebuildLeafRuntimeMap()
    {
        _listRuntimeOfLeaf.assign( _asset->getPieceCount(), constant::invalid_index::kUint32 );
        for ( uint32 index = 0; index < static_cast<uint32>( _listRuntime.size() ); ++index )
        {
            const DestructionGroup* pGroup = _state.findGroup( _listRuntime[index]._groupID );
            if ( pGroup == nullptr )
                continue;
            for ( const uint32 node : pGroup->_listNode )
            {
                const FractureNode& data = _asset->_graph._listNode[node];
                for ( uint32 leaf = data._firstLeaf; leaf < data.getLeafEnd(); ++leaf )
                {
                    _listRuntimeOfLeaf[leaf] = index;
                }
            }
        }
    }

    bool FractureBaseComponent::updateGroups( float32 deltaTime )
    {
        vector<PhysicsBodyHandle> listDestroy;
        uint32                    liveBodyCount = 0;
        bool                      bMoved        = advanceGroups( deltaTime, listDestroy, liveBodyCount );
        bMoved                                  = evictOverBudget( listDestroy, liveBodyCount ) || bMoved;
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        return bMoved;
    }

    bool FractureBaseComponent::advanceGroups( float32 deltaTime, vector<PhysicsBodyHandle>& outListDestroy, uint32& outLiveBodyCount )
    {
        bool bMoved = false;
        for ( FractureGroupState& runtime : _listRuntime )
        {
            if ( runtime._bAnchored == SW_TRUE || runtime._bGone == SW_TRUE )
                continue;
            runtime._age += deltaTime;
            if ( runtime._body.isValid() )
            {
                float3     position{};
                quaternion rotation{};
                if ( _physics->readPose( runtime._body, position, rotation ) )
                {
                    // 마지막으로 쓴 자세와 견준다. 바뀌었을 때만 옮겨야 문턱보다 느린 움직임도 쌓여 그려진다.
                    const bool bChanged = float3::isWithinDistance( position, runtime._position, MathUtil::kLooseEpsilon ) == false ||
                                          MathUtil::abs( rotation.dot( runtime._rotation ) ) < 1.0f - FractureBaseComponentInternal::kRotationChangeEpsilon;
                    if ( bChanged )
                    {
                        bMoved                = true;
                        runtime._position     = position;
                        runtime._rotation     = rotation;
                        runtime._bPoseChanged = SW_TRUE;
                    }
                }
                runtime._sleepTime = _physics->isSleeping( runtime._body ) ? runtime._sleepTime + deltaTime : 0.0f;
                // 잠들어 쉰 덩어리다. 작은 것은 바디를 제거하고(자세 고정, 정적 렌더링에 합쳐진다), 큰 것은 잠든 바디로 충돌을 유지한다.
                const bool bRemoveOnSleep = runtime._sleepTime >= getProfile()._debris._sleepRemoveTime.toSecondsFloat32() && runtime._volume < getProfile()._debris._keepCollisionVolume;
                if ( bRemoveOnSleep )
                {
                    releaseGroupRuntime( runtime, outListDestroy );
                    runtime._bFrozen = SW_TRUE;
                }
            }
            const bool bSmall              = runtime._volume < getProfile()._debris._smallVolume;
            const bool bSmallDebrisExpired = bSmall && runtime._bFading == SW_FALSE && runtime._age >= getProfile()._debris._lifetime.toSecondsFloat32();
            if ( bSmallDebrisExpired )
                runtime._bFading = SW_TRUE;
            if ( runtime._bFading == SW_TRUE )
            {
                const float32 fadeSeconds = getProfile()._debris._fadeTime.toSecondsFloat32();
                runtime._fade             = fadeSeconds > 0.0f ? runtime._fade - deltaTime / fadeSeconds : 0.0f;
                runtime._bPoseChanged     = SW_TRUE;
                bMoved                    = true;
                if ( runtime._fade <= 0.0f )
                {
                    runtime._fade  = 0.0f;
                    runtime._bGone = SW_TRUE;
                    releaseGroupRuntime( runtime, outListDestroy );
                }
            }
            if ( runtime._body.isValid() )
                ++outLiveBodyCount;
        }
        return bMoved;
    }

    bool FractureBaseComponent::evictOverBudget( vector<PhysicsBodyHandle>& outListDestroy, uint32 liveBodyCount )
    {
        bool bMoved = false;
        // 씬 예산: 장부가 씬 전체에서 고른(프레임 끝 훅 앞 — `ScenePhysicsSubsystem`) 이 오브젝트 몫을 지운다. 먼저 틱한 오브젝트가 남의 몫까지 치르지 않는다(감사 S-11).
        ScenePhysicsSubsystem* pScene = findScenePhysics();
        if ( pScene != nullptr && _debrisOwner != DebrisOwnerID::None )
        {
            vector<uint32> listEvictGroup;
            pScene->getDebrisBudget().takeRemovals( _debrisOwner, listEvictGroup );
            for ( const uint32 groupID : listEvictGroup )
            {
                FractureGroupState* pRuntime = findRuntime( groupID );
                removeDebrisBody( groupID ); // 런타임이 없어도 장부에서 뺀다 — 남으면 다음 프레임에 또 넘긴다
                if ( pRuntime == nullptr || pRuntime->_body.isValid() == false )
                    continue;
                pRuntime->_bFading = SW_TRUE;
                releaseGroupRuntime( *pRuntime, outListDestroy );
                --liveBodyCount;
                bMoved = true;
            }
        }
        // 오브젝트 예산(프로필의 maxBodies): 넘으면 이 오브젝트 안에서 오래된 것부터, 작은 것을 먼저 사라지게 한다.
        // 사라질 순서는 (큰 덩어리 여부, 생성 순서, 목록 위치)의 오름차순이다. 한 번 지울 때 바뀌는 것은 지운 덩어리뿐이라 한 번 정렬해 앞에서부터 꺼내면
        // 매번 전체를 훑는 것과 같은 순서이며(생성 순서가 같으면 앞선 목록 위치가 먼저), 초과분이 커도 O(N log N) 이다.
        vector<uint32> listEvictOrder;
        if ( liveBodyCount > getProfile()._debris._maxBodies )
        {
            for ( uint32 index = 0; index < static_cast<uint32>( _listRuntime.size() ); ++index )
            {
                const FractureGroupState& runtime = _listRuntime[index];
                if ( runtime._body.isValid() && runtime._bFading == SW_FALSE )
                    listEvictOrder.push_back( index );
            }
            VectorUtil::sort( listEvictOrder, [this]( uint32 lhs, uint32 rhs )
            {
                const FractureGroupState& left        = _listRuntime[lhs];
                const FractureGroupState& right       = _listRuntime[rhs];
                const bool                bLeftLarge  = left._volume >= getProfile()._debris._keepCollisionVolume;
                const bool                bRightLarge = right._volume >= getProfile()._debris._keepCollisionVolume;
                if ( bLeftLarge != bRightLarge )
                    return bLeftLarge == false;
                if ( left._spawnOrder != right._spawnOrder )
                    return left._spawnOrder < right._spawnOrder;
                return lhs < rhs;
            } );
        }
        size_t evictCursor = 0;
        while ( liveBodyCount > getProfile()._debris._maxBodies )
        {
            if ( evictCursor >= listEvictOrder.size() )
                break;
            FractureGroupState* pOldest = &_listRuntime[listEvictOrder[evictCursor++]];
            pOldest->_bFading           = SW_TRUE;
            releaseGroupRuntime( *pOldest, outListDestroy );
            --liveBodyCount;
            bMoved = true;
        }
        return bMoved;
    }

    void FractureBaseComponent::writePiecePoses()
    {
        const quaternion inverseObject = FractureBaseComponentInternal::inverse( _objectRotation );
        float32          maxOffset     = 0.0f; // 경계는 움직이지 않은 그룹까지 덮는다
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            maxOffset = MathUtil::max( maxOffset, float3::getDistance( runtime._position, _objectPosition ) / _objectScale );
        }
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listPiecePose.size() ); ++leaf )
        {
            const uint32 runtimeIndex = leaf < _listRuntimeOfLeaf.size() ? _listRuntimeOfLeaf[leaf] : constant::invalid_index::kUint32;
            if ( runtimeIndex >= _listRuntime.size() )
                continue;
            const FractureGroupState& runtime = _listRuntime[runtimeIndex];
            if ( _bPoseDirty == SW_FALSE && runtime._bPoseChanged == SW_FALSE )
                continue;
            const quaternion rotation = inverseObject * runtime._rotation;
            const float3     offset   = float3::transform( runtime._position - _objectPosition, inverseObject ) / _objectScale;
            const float32    scale    = runtime._bGone == SW_TRUE ? 0.0f : runtime._fade;
            _listPiecePose[leaf]      = FractureRenderUnits::makeBoneTransform( _asset->_graph._listNode[leaf]._centroid, rotation, offset, scale );
        }
        for ( FractureGroupState& runtime : _listRuntime )
        {
            runtime._bPoseChanged = SW_FALSE;
        }
        GameObject& owner = getOwner();
        _renderUnits.writePoses( owner, *_asset, _listPiecePose, maxOffset );
    }

    void FractureBaseComponent::setBaked( bool bBaked )
    {
        GameObject& owner = getOwner();
        if ( _asset == nullptr )
            return;
        _renderUnits.setBaked( owner, *_asset, _listPiecePose, bBaked );
    }

    // --- 질의 -------------------------------------------------------------------------------------------------------------------

    optional<uint32> FractureBaseComponent::findGroupOfBody( PhysicsBodyHandle body ) const
    {
        if ( body.isValid() == false )
            return nullopt;
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            if ( runtime._body == body )
                return runtime._groupID;
        }
        for ( uint32 leaf = 0; leaf < static_cast<uint32>( _listLeafStaticBody.size() ); ++leaf )
        {
            if ( _listLeafStaticBody[leaf] == body )
                return _state.getGroupOfLeaf( leaf );
        }
        return nullopt;
    }

    // `_listRuntime` 은 그룹 번호 오름차순이다(그룹 변경 뒤 정렬, 복원은 상태의 오름차순 그룹 순서) — 사건 · 충돌마다 부르는 곳이라 이분 탐색한다.
    FractureGroupState* FractureBaseComponent::findRuntime( uint32 groupID )
    {
        return VectorUtil::findSortedBy<&FractureGroupState::_groupID>( _listRuntime, groupID );
    }

    const FractureGroupState* FractureBaseComponent::findRuntime( uint32 groupID ) const
    {
        return VectorUtil::findSortedBy<&FractureGroupState::_groupID>( _listRuntime, groupID );
    }

    uint32 FractureBaseComponent::getDynamicBodyCount() const
    {
        uint32 count = 0;
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            count += runtime._body.isValid() ? 1u : 0u;
        }
        return count;
    }

    uint32 FractureBaseComponent::getStaticBodyCount() const
    {
        uint32 count = 0;
        for ( const PhysicsBodyHandle& body : _listLeafStaticBody )
        {
            count += body.isValid() ? 1u : 0u;
        }
        return count;
    }

    uint32 FractureBaseComponent::getDebrisGroupCount() const
    {
        uint32 count = 0;
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            count += ( runtime._bAnchored == SW_FALSE && runtime._bGone == SW_FALSE ) ? 1u : 0u;
        }
        return count;
    }

    MeshComponent* FractureBaseComponent::resolveIntactMesh() const
    {
        GameObjectManager* pManager = findMutableManager();
        return ( pManager != nullptr && _intactMesh.isValid() ) ? pManager->resolveComponent( _intactMesh ) : nullptr;
    }

    bool FractureBaseComponent::isReachedBy( const float3& worldCenter, float32 radius ) const
    {
        float3     position{};
        quaternion rotation{};
        float32    scale = 0.0f;
        if ( readObjectPose( position, rotation, scale ) == false )
            return false;
        if ( _asset == nullptr )
            return float3::getDistance( position, worldCenter ) <= radius;
        const float3  center      = ( _asset->_boundsMin + _asset->_boundsMax ) * 0.5f;
        const float32 boundRadius = float3::getDistance( _asset->_boundsMax, center ) * scale;
        const float3  worldBounds = position + float3::transform( center * scale, rotation );
        return float3::getDistance( worldBounds, worldCenter ) <= radius + boundRadius;
    }

    // --- 네트워크 ---------------------------------------------------------------------------------------------------------------

    void FractureBaseComponent::addDebrisBody( uint32 groupID, bool bLarge )
    {
        ScenePhysicsSubsystem* pScene = findScenePhysics();
        if ( pScene == nullptr )
            return;
        if ( _debrisOwner == DebrisOwnerID::None )
            _debrisOwner = pScene->getDebrisBudget().addOwner();
        pScene->getDebrisBudget().addBody( _debrisOwner, groupID, bLarge );
    }

    void FractureBaseComponent::removeDebrisBody( uint32 groupID )
    {
        ScenePhysicsSubsystem* pScene = findScenePhysics();
        if ( pScene != nullptr && _debrisOwner != DebrisOwnerID::None )
            pScene->getDebrisBudget().removeBody( _debrisOwner, groupID );
    }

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
        return _pendingDamage.isEmpty() == false;
    }

    WorldOrigin FractureBaseComponent::getManagerWorldOrigin() const
    {
        const GameObjectManager* const pManager = findManager();
        return pManager != nullptr ? pManager->getWorldOrigin() : WorldOrigin{};
    }

    void FractureBaseComponent::collectGroupPoses( vector<FractureGroupPose>& outListPose ) const
    {
        outListPose.clear();
        const WorldOrigin origin = getManagerWorldOrigin();
        for ( const FractureGroupState& runtime : _listRuntime )
        {
            if ( runtime._bAnchored == SW_TRUE )
                continue;
            FractureGroupPose pose;
            pose._position                 = origin.toAbsolute( runtime._position );
            pose._rotation                 = runtime._rotation;
            pose._center                   = pose._position;
            pose._groupID                  = runtime._groupID;
            const DestructionGroup* pGroup = _state.findGroup( runtime._groupID );
            if ( pGroup != nullptr )
            {
                float3 localCenter{};
                (void)_state.computeGroupMass( *pGroup, localCenter );
                pose._center = pose._position + float3::transform( localCenter * _objectScale, runtime._rotation );
            }
            pose._volume   = runtime._volume;
            pose._bResting = ( runtime._body.isValid() == false || runtime._sleepTime > 0.0f ) ? SW_TRUE : SW_FALSE;
            pose._bGone    = runtime._bGone;
            pose._bDriven  = runtime._bDriven;
            pose._bHasBody = runtime._body.isValid() ? SW_TRUE : SW_FALSE;
            pose._layer    = runtime._layer;
            outListPose.push_back( pose );
        }
    }

    void FractureBaseComponent::makeNetworkSnapshot( vector<uint8>& outBytes ) const
    {
        vector<uint8> stateBytes;
        _state.writeSnapshot( stateBytes );
        vector<FractureGroupPose> listPose;
        collectGroupPoses( listPose );
        FractureNetworkSync::writeSnapshot( stateBytes, listPose, outBytes );
    }

    void FractureBaseComponent::applyNetworkSnapshot( const uint8* pData, size_t size )
    {
        if ( pData == nullptr || size == 0 )
            return;
        if ( size > FractureNetworkSync::kMaxSnapshotBytes )
        {
            SW_LOG_WARNING_ONCE_ID( "FractureComponent.SnapshotTooLarge", "'%#': fracture snapshot of %# bytes is over the %# byte limit - dropped", getOwnerName().c_str(),
                                    size, FractureNetworkSync::kMaxSnapshotBytes );
            return;
        }
        FracturePendingDamage pending;
        pending._type = FracturePendingDamage::Type::Snapshot;
        pending._snapshotBytes.assign( pData, pData + size );
        queuePending( std::move( pending ) );
    }

    void FractureBaseComponent::queuePending( FracturePendingDamage&& pending )
    {
        if ( _pendingDamage.push( std::move( pending ) ) )
            return;
        SW_LOG_WARNING_ONCE_ID( "FractureComponent.PendingDamageFull", "'%#': %# fracture events are already waiting for the physics frame - the new one is dropped",
                                getOwnerName().c_str(), FractureNetworkSync::kMaxPendingDamage );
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
                                getOwnerName().c_str(), FractureNetworkSync::kMaxDriveTargets, groupID );
    }

    void FractureBaseComponent::applyDriveTargets()
    {
        vector<FractureGroupPose> listDrive;
        _networkSync.takeDriveTargets( listDrive );
        if ( _physics == nullptr )
            return;
        const WorldOrigin origin = getManagerWorldOrigin();
        for ( const FractureGroupPose& target : listDrive )
        {
            FractureGroupState* pRuntime         = findRuntime( target._groupID );
            const bool          bSkipGroupTarget = pRuntime == nullptr || pRuntime->_bAnchored == SW_TRUE || pRuntime->_bGone == SW_TRUE;
            if ( bSkipGroupTarget )
                continue;
            const DestructionGroup* pGroup = _state.findGroup( target._groupID );
            if ( pGroup == nullptr )
                continue;
            // 질량 중심에서 그룹 원점(오브젝트 원점이 있는 위치)으로 옮긴다.
            float3 localCenter{};
            (void)_state.computeGroupMass( *pGroup, localCenter );
            if ( pRuntime->_bDriven == SW_FALSE && pRuntime->_body.isValid() )
                _physics->setBodyKinematic( pRuntime->_body );
            pRuntime->_bDriven       = SW_TRUE;
            pRuntime->_drivePosition = origin.toLocal( target._center - float3::transform( localCenter * _objectScale, target._rotation ) );
            pRuntime->_driveRotation = target._rotation;
            if ( pRuntime->_body.isValid() == false )
            {
                // 바디를 제거한(쉬는) 그룹은 자세만 옮긴다. 렌더링이 따라온다.
                pRuntime->_position = pRuntime->_drivePosition;
                pRuntime->_rotation = target._rotation;
                _bPoseDirty         = SW_TRUE;
            }
        }
    }

    void FractureBaseComponent::applySnapshotNow( ScenePhysicsSubsystem& physics, const vector<uint8>& bytes )
    {
        _restoredSnapshotBytes.clear(); // 이 뒤로는 구조 상태가 곧 상태다(맞지 않는 바이트는 아래가 알리고 버린다)
        const utf8*               pOwnerName = getOwnerName().c_str();
        vector<uint8>             stateBytes;
        vector<FractureGroupPose> listPose;
        const ReadResult          result = FractureNetworkSync::readSnapshot( bytes, stateBytes, listPose );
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
        // 기록은 이 상태 뒤의 사건부터 다시 센다 — 앞 사건은 상태가 통째로 담았다.
        _eventLog._listEvent.clear();
        _eventLog._firstEvent = _state.getEventCount();
        _listEventGroupPose.clear();
        recordRecentStateHash();

        // 아직 온전하고 스냅샷도 한 덩어리 그대로면 바디나 렌더링을 바꿀 것이 없다(변형만 쌓였다).
        const vector<DestructionGroup>& listGroup = _state.getGroups();
        const bool                      bIntact   = listGroup.size() == 1 && listGroup[0]._id == 1;
        if ( bIntact && _bFractured == SW_FALSE )
            return;
        if ( _bFractured == SW_FALSE && activate( physics ) == false )
            return;

        // 그룹 런타임을 모두 해제하고 스냅샷의 그룹마다 다시 생성한다(정적 잎 바디는 `syncStaticBodies` 가 맞춘다).
        vector<PhysicsBodyHandle> listDestroy;
        for ( FractureGroupState& runtime : _listRuntime )
        {
            releaseGroupRuntime( runtime, listDestroy );
        }
        _listRuntime.clear();
        for ( const DestructionGroup& group : listGroup )
        {
            FractureGroupState runtime;
            runtime._groupID   = group._id;
            runtime._position  = _objectPosition;
            runtime._rotation  = _objectRotation;
            runtime._bAnchored = group._bAnchored;
            if ( runtime._bAnchored == SW_FALSE )
            {
                const FractureGroupPose* pPose = VectorUtil::findSortedBy<&FractureGroupPose::_groupID>( listPose, group._id ); // 읽기가 오름차순을 보장한다
                if ( pPose != nullptr && pPose->_bGone == SW_TRUE )
                {
                    runtime._bGone = SW_TRUE;
                    runtime._fade  = 0.0f;
                }
                else
                {
                    if ( pPose != nullptr )
                    {
                        runtime._position = getManagerWorldOrigin().toLocal( pPose->_position );
                        runtime._rotation = pPose->_rotation;
                    }
                    spawnGroup( runtime, group, float3{}, float3{} );
                    // 받는 쪽의 덩어리는 서버 자세를 따른다. 멈춘 덩어리의 자세는 다시 오지 않으므로 스냅샷 자세에서 키네마틱으로 둔다.
                    const bool bKinematicFromSnapshot = _bAuthority == false && pPose != nullptr && isChunkVolume( runtime._volume ) && runtime._body.isValid();
                    if ( bKinematicFromSnapshot )
                    {
                        _physics->setBodyKinematic( runtime._body );
                        runtime._bDriven       = SW_TRUE;
                        runtime._drivePosition = runtime._position;
                        runtime._driveRotation = runtime._rotation;
                    }
                }
            }
            _listRuntime.push_back( runtime );
        }
        syncStaticBodies( listDestroy );
        if ( listDestroy.empty() == false )
            _physics->destroyBodies( listDestroy );
        rebuildLeafRuntimeMap();
        _bPoseDirty = SW_TRUE;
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
        _objectPosition += delta;
        for ( FractureGroupState& runtime : _listRuntime )
        {
            runtime._position += delta; // 바디는 물리 씬이 옮겼다
            runtime._drivePosition += delta;
        }
    }

    void FractureBaseComponent::onUnregister( GameObjectManager& manager )
    {
        PhysicsComponent::onUnregister( manager );
        _pLeafShapeTable = nullptr;
    }

    SW_COMPONENT_STATE_CODEC( FractureBaseComponent )
} // namespace sw
