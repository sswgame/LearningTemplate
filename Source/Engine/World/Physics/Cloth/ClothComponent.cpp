#include "pch.h"

#include "Engine/World/Physics/Cloth/ClothComponent.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/Field/WindComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        /** @brief 칸 하나의 인덱스 수입니다(양면 삼각형 넷). */
        constexpr size_t kClothIndexCountPerCell = 12;
    } // namespace

    /** @brief 그리는 정점을 만드는 입력의 사본입니다. 만든 뒤 바꾸지 않습니다 — 워커가 컴포넌트를 읽지 않고 이것만 읽는다. */
    struct ClothRenderInput
    {
        vector<float3> _listWorldVertex; ///< 격자 정점(월드, `ClothComponent::getVertices` 순서). 수는 열 × 행이다
        float4x4       _worldToLocal{};
        uint32         _columnCount{ 0 };
        uint32         _rowCount{ 0 };

        /** @brief 그릴 정점 수입니다(앞 · 뒷면). */
        uint32 getRenderVertexCount() const { return static_cast<uint32>( _listWorldVertex.size() ) * 2u; }
        /** @brief 양면 정점(앞면 격자 뒤에 뒷면 격자)을 메시 공간으로 옮겨 빈 @p outListVertex 에 담습니다. 뒷면 정점은 노멀이 반대다. */
        void populateVertices( vector<MeshVertex>& outListVertex ) const
        {
            const float32 uStep = 1.0f / static_cast<float32>( _columnCount - 1 );
            const float32 vStep = 1.0f / static_cast<float32>( _rowCount - 1 );
            // 앞면 정점은 격자 번호, 뒷면 정점은 그 뒤 격자 번호 자리다 — 삼각형은 `makeRenderIndices` 가 잇는다.
            // 노멀 · 탄젠트는 모프 컴퓨트가 삼각형 감김에서 구한다. 여기의 노멀은 첫 기하의 자리 값일 뿐이다.
            const uint32 gridCount = static_cast<uint32>( _listWorldVertex.size() );
            outListVertex.reserve( getRenderVertexCount() );
            for ( uint32 index = 0; index < gridCount; ++index )
            {
                const float2 uv{ static_cast<float32>( index % _columnCount ) * uStep, static_cast<float32>( index / _columnCount ) * vStep };
                outListVertex.push_back( MeshVertex::make( float3::transform( _listWorldVertex[index], _worldToLocal ), float3{ 0.0f, 0.0f, 1.0f }, uv ) );
            }
            for ( uint32 index = 0; index < gridCount; ++index )
            {
                const MeshVertex front = outListVertex[index];
                outListVertex.push_back( MeshVertex::make( front.getPosition(), float3{ 0.0f, 0.0f, -1.0f }, front.getUV() ) );
            }
        }
    };

    ClothComponent::ClothComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _listVertex{}
        , _renderInput{}
        , _listPinBoneWorld{}
        , _renderMesh{}
        , _renderColumnCount{ 0 }
        , _softBody{}
        , _bPinBoneErrorReported{ SW_FALSE }
        , _bSkeletalMeshErrorReported{ SW_FALSE }
        , _bLODSuspended{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ClothComponent::setLOD( int32 maxLOD, const vector<uint32>& listLODIterationCount )
    {
        _maxLOD                = maxLOD;
        _listLODIterationCount = listLODIterationCount;
    }

    uint32 ClothComponent::computeLODIterationCount( uint8 lodGrade ) const
    {
        const uint32 count = lodGrade == 0 || _listLODIterationCount.empty() ? _iterationCount
                                                                             : _listLODIterationCount[MathUtil::min( static_cast<size_t>( lodGrade ) - 1u, _listLODIterationCount.size() - 1u )];
        return MathUtil::clamp( count, kMinIterationCount, kMaxIterationCount );
    }

    const SkeletalMeshComponent* ClothComponent::findSkeletalMesh() const
    {
        // 이 오브젝트부터 부모로 올라가며 처음 만난 스켈레탈 메시(헤어 카드 · 망토 오브젝트를 캐릭터의 자식으로 두면 그 캐릭터의 메시다).
        const SkeletalMeshComponent* pSkeletal = nullptr;
        for ( const GameObject* pObject = &getOwner(); pObject != nullptr && pSkeletal == nullptr; pObject = pObject->getParent() )
        {
            pSkeletal = pObject->getComponent<SkeletalMeshComponent>();
        }
        return pSkeletal;
    }

    uint8 ClothComponent::readLODGrade() const
    {
        const SkeletalMeshComponent* pSkeletal = findSkeletalMesh();
        return pSkeletal != nullptr ? pSkeletal->getAnimationLODState()._lodGrade : 0;
    }

    float3 ClothComponent::computeGridVertex( uint32 row, uint32 column ) const
    {
        const float32 stepX = _width / static_cast<float32>( _columnCount - 1 );
        const float32 stepY = _height / static_cast<float32>( _rowCount - 1 );
        return float3{ static_cast<float32>( column ) * stepX - _width * 0.5f, -static_cast<float32>( row ) * stepY, 0.0f };
    }

    template <typename TFunction>
    void ClothComponent::forEachGridCell( TFunction&& function ) const
    {
        for ( uint32 row = 0; row + 1 < _rowCount; ++row )
        {
            for ( uint32 column = 0; column + 1 < _columnCount; ++column )
            {
                const uint32 topLeft    = row * _columnCount + column;
                const uint32 bottomLeft = topLeft + _columnCount;
                function( topLeft, bottomLeft, topLeft + 1, bottomLeft + 1 );
            }
        }
    }

    void ClothComponent::makeRestVertices( const float3& position, const quaternion& rotation, vector<float3>& outListVertex ) const
    {
        outListVertex.clear();
        if ( _columnCount < 2 || _rowCount < 2 )
            return;
        const float4x4 pose = float4x4::makeTrs( position, rotation, float3{ 1.0f, 1.0f, 1.0f } );
        outListVertex.reserve( static_cast<size_t>( _columnCount ) * _rowCount );
        for ( uint32 row = 0; row < _rowCount; ++row )
        {
            for ( uint32 column = 0; column < _columnCount; ++column )
            {
                outListVertex.push_back( float3::transform( computeGridVertex( row, column ), pose ) );
            }
        }
    }

    void ClothComponent::applyLODIterationCount( ScenePhysicsSubsystem& physics, uint8 lodGrade )
    {
        IPhysicsScene3D* const pScene   = physics.getScene3D();
        const uint32           count    = computeLODIterationCount( lodGrade );
        const bool             bHasBody = pScene != nullptr && _softBody.isValid();
        if ( bHasBody == false || count == _appliedIterationCount )
            return;
        pScene->setSoftBodyIterationCount( _softBody, count );
        _appliedIterationCount = count;
    }

    void ClothComponent::setPinMode( ClothPinMode pinMode )
    {
        _pinMode = pinMode;
        requestRebuild();
    }

    void ClothComponent::setLayer( const hashed_string& layer )
    {
        _layer = layer;
        requestRebuild();
    }

    bool ClothComponent::tryGetBoneWorld( const hashed_string& boneName, float4x4& outBoneWorld ) const
    {
        // 조상 스켈레탈 메시가 마지막으로 구한 모델 공간 본 행렬 × 그 컴포넌트의 월드 행렬(망토 오브젝트를 캐릭터의 자식으로 두면 목 · 등 본을 따른다).
        // 천을 그리는 메시는 이 오브젝트의 스켈레탈이 아닌 메시 컴포넌트다.
        const SkeletalMeshComponent* pSkeletal = findSkeletalMesh();
        float4x4                     boneModel;
        if ( pSkeletal == nullptr || pSkeletal->tryGetBoneModelTransform( boneName, boneModel ) == false )
            return false;
        outBoneWorld = boneModel * pSkeletal->getWorldMatrix(); // 행-벡터 규격: 로컬 다음 부모
        return true;
    }

    bool ClothComponent::tryGetPinBoneWorlds( vector<float4x4>& outListBoneWorld ) const
    {
        outListBoneWorld.clear();
        outListBoneWorld.reserve( _listPinBone.size() );
        for ( const hashed_string& boneName : _listPinBone )
        {
            float4x4 boneWorld;
            if ( tryGetBoneWorld( boneName, boneWorld ) == false )
                return false;
            outListBoneWorld.push_back( boneWorld );
        }
        return true;
    }

    bool ClothComponent::tryGetPinPose( float3& outPosition, quaternion& outRotation ) const
    {
        // 본이 없거나 둘 이상(스킨 — 몸은 오브젝트 자리에 서고 고정 정점을 뼈 가중으로 따른다)이면 오브젝트 자세다. 둘 이상이면 뼈가 모두 있어야 한다.
        if ( _listPinBone.size() != 1 )
        {
            // 뼈가 있는지만 본다 — 행렬 목록은 스킨을 걸 때(`applySkinningPose`) 한 번만 만든다(프레임마다 불린다).
            float4x4 boneWorld;
            for ( const hashed_string& boneName : _listPinBone )
            {
                if ( tryGetBoneWorld( boneName, boneWorld ) == false )
                    return false;
            }
            float3 scale;
            return PhysicsComponent::readWorldPose( *this, outPosition, outRotation, scale );
        }
        float4x4 boneWorld;
        if ( tryGetBoneWorld( _listPinBone[0], boneWorld ) == false )
            return false;
        float3 scale;
        return boneWorld.decomposeLossy( scale, outRotation, outPosition );
    }

    bool ClothComponent::isSkinnedPin() const
    {
        return _listPinBone.size() >= 2 && _pinMode != ClothPinMode::None;
    }

    void ClothComponent::computePinSkinWeights( uint32 column, PhysicsSoftBodySkinnedVertex& outSkinned ) const
    {
        // 뼈 i 는 윗변의 열 비율 i / (뼈 수 - 1) 자리에 선다(망토: 왼 어깨 · 등 · 오른 어깨). 열은 이웃한 두 뼈 사이를 선형으로 나눈다.
        const uint32  boneCount = static_cast<uint32>( _listPinBone.size() );
        const float32 fraction  = _columnCount > 1 ? static_cast<float32>( column ) / static_cast<float32>( _columnCount - 1 ) : 0.0f;
        const float32 span      = fraction * static_cast<float32>( boneCount - 1 );
        const uint32  lowBone   = MathUtil::min( static_cast<uint32>( span ), boneCount - 2 );
        const float32 highShare = span - static_cast<float32>( lowBone );
        // 가중 0 은 넣지 않는다 — Jolt 는 처음 만난 가중 0 을 목록의 끝으로 읽는다.
        outSkinned._weightCount = 0;
        if ( highShare < 1.0f )
            outSkinned._arrWeight[outSkinned._weightCount++] = PhysicsSoftBodySkinnedVertex::SkinWeight{ lowBone, 1.0f - highShare };
        if ( highShare > 0.0f )
            outSkinned._arrWeight[outSkinned._weightCount++] = PhysicsSoftBodySkinnedVertex::SkinWeight{ lowBone + 1, highShare };
    }

    PhysicsSoftBodyDesc ClothComponent::makeSoftBodyDesc( const float3& position, const quaternion& rotation, uint8 layer ) const
    {
        PhysicsSoftBodyDesc desc;
        desc._position          = position;
        desc._rotation          = rotation;
        desc._layer             = layer;
        desc._stretchCompliance = _stretchCompliance;
        desc._shearCompliance   = _shearCompliance;
        desc._bendCompliance    = _bendCompliance;
        desc._linearDamping     = _linearDamping;
        desc._friction          = _friction;
        desc._gravityFactor     = _gravityFactor;
        desc._vertexRadius      = _vertexRadius;
        desc._iterationCount    = _iterationCount;
        desc._userData          = getOwner().getObjectID();
        if ( _columnCount < 2 || _rowCount < 2 )
        {
            // 빈 서술자는 `createSoftBody` 가 오류로 거절한다(천을 만들지 않는다).
            SW_LOG_ERROR_ID( "ClothComponent.ClothNeedsLeastX", "Cloth needs at least 2 x 2 vertices (got %# x %#)", _columnCount, _rowCount );
            return desc;
        }

        // 격자 — 행 우선, 윗줄(y = 0)부터 아래(−Y)로. 윗변 가운데가 오브젝트 자리다.
        desc._listVertex.reserve( static_cast<size_t>( _columnCount ) * _rowCount );
        for ( uint32 row = 0; row < _rowCount; ++row )
        {
            for ( uint32 column = 0; column < _columnCount; ++column )
            {
                desc._listVertex.push_back( computeGridVertex( row, column ) );
            }
        }
        desc._listTriangleIndex.reserve( static_cast<size_t>( _columnCount - 1 ) * ( _rowCount - 1 ) * 6 );
        forEachGridCell( [&desc]( uint32 topLeft, uint32 bottomLeft, uint32 topRight, uint32 bottomRight )
        { desc._listTriangleIndex.insert( desc._listTriangleIndex.end(), { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight } ); } );
        switch ( _pinMode )
        {
            case ClothPinMode::None:
            {
                break;
            }
            case ClothPinMode::TopEdge:
            {
                for ( uint32 column = 0; column < _columnCount; ++column )
                {
                    desc._listPinnedVertex.push_back( column );
                }
                break;
            }
            case ClothPinMode::TopCorners:
            {
                desc._listPinnedVertex.insert( desc._listPinnedVertex.end(), { 0u, _columnCount - 1 } );
                break;
            }
        }
        const size_t freeVertexCount = desc._listVertex.size() - desc._listPinnedVertex.size();
        desc._vertexMass             = _mass / static_cast<float32>( freeVertexCount );
        if ( isSkinnedPin() == false )
            return desc;

        // 뼈 둘 이상 — 고정 정점을 질량 없는 고정 대신 뼈 가중 스킨 구속(최대 거리 0)으로 바꾼다. 바인드 자세는 지금 뼈 자세다(만드는 순간의 자세에 매달린다).
        vector<float4x4> listBoneWorld;
        if ( tryGetPinBoneWorlds( listBoneWorld ) == false )
        {
            SW_LOG_ERROR_ID( "ClothComponent.ClothPinBonesNot", "Cloth pin bones are not all on the skeletal mesh - the cloth is not created" );
            return PhysicsSoftBodyDesc{}; // 빈 서술자는 `createSoftBody` 가 오류로 거절한다
        }
        const float4x4 worldToBody = float4x4::makeTrs( position, rotation, float3{ 1.0f, 1.0f, 1.0f } ).inverse();
        desc._listInverseBind.reserve( listBoneWorld.size() );
        for ( const float4x4& boneWorld : listBoneWorld )
        {
            desc._listInverseBind.push_back( ( boneWorld * worldToBody ).inverse() ); // 서술자 로컬 → 뼈 로컬(행-벡터: 뼈의 몸 기준 자세의 역)
        }
        desc._listSkinnedVertex.reserve( desc._listPinnedVertex.size() );
        for ( const uint32 vertexIndex : desc._listPinnedVertex )
        {
            PhysicsSoftBodySkinnedVertex skinned;
            skinned._vertex      = vertexIndex;
            skinned._maxDistance = 0.0f;
            computePinSkinWeights( vertexIndex % _columnCount, skinned );
            desc._listSkinnedVertex.push_back( skinned );
        }
        desc._listPinnedVertex.clear();
        return desc;
    }

    void ClothComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&ClothComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&ClothComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        // 프레임 끝은 천을 묶음으로 받아 메시 짓기를 나눠 돌린다.
        registerFixedStepFunction( manager, FixedStepGroup::FrameEnd, &ClothComponent::runFrameEndBatch );
    }

    void ClothComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr )
            return;
        // 순간이동은 천을 그 자리에 다시 건다(정점이 먼 곳에서 끌려오지 않게).
        const bool bTeleported = consumeTeleport();
        if ( consumeRebuild() || bTeleported )
            releasePhysics( physics );
        float3     position;
        quaternion rotation;
        if ( tryGetPinPose( position, rotation ) == false )
        {
            // 정한 본이 없다 — 오브젝트 자세로 대신 걸면 엉뚱한 자리에서 흔들린다. 천을 내리고 한 번 알린다.
            if ( _bPinBoneErrorReported == SW_FALSE )
                SW_LOG_ERROR_ID( "ClothComponent.ClothPinBonesNamed", "Cloth pin bones (%# named) are not all on this object's skeletal mesh - the cloth is not simulated", static_cast<uint64>( _listPinBone.size() ) );
            _bPinBoneErrorReported = SW_TRUE;
            releasePhysics( physics );
            return;
        }
        _bPinBoneErrorReported = SW_FALSE;
        // LOD: 등급이 `_maxLOD` 를 넘으면 천을 내리고 고정 자세의 쉬는 격자를 그린다. 돌아오면 아래에서 지금 자세로 새로 만든다(옛 정점에서 잇지 않는다).
        const uint8 lodGrade = readLODGrade();
        if ( isSimulatedAtLOD( lodGrade ) == false )
        {
            releasePhysics( physics );
            _bLODSuspended = SW_TRUE;
            makeRestVertices( position, rotation, _listVertex );
            return;
        }
        _bLODSuspended      = SW_FALSE;
        const bool bSkinned = isSkinnedPin();
        if ( _softBody.isValid() == false )
        {
            const optional<uint8> layer = physics.resolveLayer( _layer );
            if ( layer.has_value() == false )
                return; // 천 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다)
            _softBody              = pScene->createSoftBody( makeSoftBodyDesc( position, rotation, *layer ) );
            _appliedIterationCount = _softBody.isValid() ? _iterationCount : 0u;
            applyLODIterationCount( physics, lodGrade );
            // 스킨 — 만든 프레임에 뼈 자세를 한 번 바로 둔다(스킨 위치로 곧장). 다음 프레임부터는 구속이 끌어당긴다.
            if ( bSkinned && _softBody.isValid() )
                applySkinningPose( physics, true );
            return;
        }
        applyLODIterationCount( physics, lodGrade );
        if ( bSkinned )
        {
            applySkinningPose( physics, false );
            return;
        }
        pScene->setSoftBodyPinnedTransform( _softBody, position, rotation );
    }

    void ClothComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        const GameObjectManager* const pManager = findManager();
        IPhysicsScene3D* const         pScene   = context.getPhysics().getScene3D();
        const bool                     bNoCloth = _softBody.isValid() == false || pScene == nullptr || pManager == nullptr;
        if ( bNoCloth )
            return;
        // shortcut: 천 자리 한 점만 잰다. 천이 힘장 가장자리에 걸쳐 일부만 날려야 하면 면마다 재는 물리 씬 함수를 둔다.
        const ForceFieldSubsystem& forceField = pManager->getSubsystem<ForceFieldSubsystem>();
        const float3               position   = getWorldPosition();
        // 지역 필드의 중력 배율(반중력)은 공기 속도로 옮길 수 없다 — 항력이 0 인 천도 받는다.
        pScene->setSoftBodyGravityFactor( _softBody, _gravityFactor * forceField.computeGravityScale( position ) );
        if ( _windDrag <= 0.0f )
            return;
        // 돌풍의 시각은 씬에 하나다 — 천마다 세면 생긴 때가 다른 천끼리 위상이 어긋난다.
        const float3 airVelocity = forceField.computeAirVelocity( position, forceField.computeWindVelocity( position ) );
        const bool   bStillAir   = forceField.hasWind() == false && airVelocity.getLengthSquared() <= 0.0f;
        if ( bStillAir )
            return; // 공기가 없는 씬의 천에는 항력도 걸지 않는다(이제까지와 같다)
        pScene->applySoftBodyWind( _softBody, airVelocity, WindSettings::kAirDensity * _windDrag, context.getFixedDeltaTime().count() );
    }

    void ClothComponent::applySkinningPose( ScenePhysicsSubsystem& physics, bool bHardSkinAll )
    {
        IPhysicsScene3D* const pScene = physics.getScene3D();
        if ( pScene == nullptr || tryGetPinBoneWorlds( _listPinBoneWorld ) == false )
            return; // `onPhysicsFrameBegin` 이 같은 프레임에 씬과 뼈를 이미 확인했다
        pScene->setSoftBodySkinningPose( _softBody, _listPinBoneWorld, bHardSkinAll );
    }

    vector<uint32> ClothComponent::makeRenderIndices() const
    {
        const uint32   backOffset = _columnCount * _rowCount;
        vector<uint32> listIndex;
        listIndex.reserve( static_cast<size_t>( _columnCount - 1 ) * ( _rowCount - 1 ) * kClothIndexCountPerCell );
        forEachGridCell( [&listIndex, backOffset]( uint32 topLeft, uint32 bottomLeft, uint32 topRight, uint32 bottomRight )
        {
            // 앞면은 격자 삼각형 그대로(정면에서 바깥을 향한 감김), 뒷면은 감김을 뒤집는다.
            for ( const uint32 index : { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight } )
            {
                listIndex.push_back( index );
            }
            for ( const uint32 index : { topLeft, topRight, bottomLeft, topRight, bottomRight, bottomLeft } )
            {
                listIndex.push_back( backOffset + index );
            }
        } );
        return listIndex;
    }

    bool ClothComponent::readFrameEndVertices( const FixedStepContext& context )
    {
        if ( _bLODSuspended == SW_TRUE )
            return true; // LOD 로 내린 동안의 쉬는 격자(`onPhysicsFrameBegin` 이 채웠다)
        const IPhysicsScene3D* pScene = context.getPhysics().findScene3D();
        if ( pScene == nullptr || _softBody.isValid() == false )
            return false;
        (void)pScene->tryGetSoftBodyVertices( _softBody, _listVertex );
        return true;
    }

    void ClothComponent::runFrameEndBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count )
    {
        // 차례: 천마다 읽기 · 준비하고 정점 만들기를 워커에 넘기기 → 새 메시만 나눠 짓기 → 메시 컴포넌트에 걸기(목록 순).
        // 넘긴 일은 여기서 기다리지 않는다 — 수집이 경계 · 정점을 읽을 때 메시가 기다린다.
        vector<RenderUpdate>  listUpdate;
        vector<RenderUpdate*> listNewMesh;
        listUpdate.reserve( count ); // 아래가 칸의 주소를 담는다
        for ( uint32 index = 0; index < count; ++index )
        {
            ClothComponent& cloth = *static_cast<ClothComponent*>( ppComponent[index] );
            RenderUpdate    update;
            if ( cloth.readFrameEndVertices( context ) == false || cloth.tryPrepareRenderUpdate( update ) == false )
                continue;
            RenderUpdate& stored = listUpdate.emplace_back( update );
            if ( stored._bNewMesh == SW_TRUE )
                listNewMesh.push_back( &stored );
            else
                cloth.buildRenderMesh( stored );
        }
        // 새 메시는 첫 기하(정렬하는 탄젠트 · 인덱스)를 바로 걸어야 해서 기다린다. 작업자는 제 칸의 천 하나만 만진다 — 읽는 것은 그 천의 입력 사본 · 격자 값, 쓰는 것은 그 천의 메시와 칸의 결과다.
        EngineThreadAccess::parallelFor( span<RenderUpdate*>( listNewMesh ), ParallelSchedule::serialBelow( 2 ),
                                         []( uint32 /*updateIndex*/, RenderUpdate*& pUpdate )
        { pUpdate->_pCloth->buildRenderMesh( *pUpdate ); } );
        for ( const RenderUpdate& update : listUpdate )
        {
            update._pCloth->commitRenderUpdate( update );
        }
    }

    bool ClothComponent::isRenderPositionCurrent( const float4x4& worldToLocal ) const
    {
        if ( _renderInput == nullptr || _renderInput->_listWorldVertex.size() != _listVertex.size() )
            return false;
        for ( size_t index = 0; index < _listVertex.size(); ++index )
        {
            if ( float3::transform( _listVertex[index], worldToLocal ) != float3::transform( _renderInput->_listWorldVertex[index], _renderInput->_worldToLocal ) )
                return false; // 움직이는 천은 고정 정점 다음에서 바로 끝난다
        }
        return true;
    }

    void ClothComponent::updateRenderMesh()
    {
        RenderUpdate update;
        if ( tryPrepareRenderUpdate( update ) == false )
            return;
        buildRenderMesh( update );
        commitRenderUpdate( update );
    }

    bool ClothComponent::tryPrepareRenderUpdate( RenderUpdate& outUpdate )
    {
        GameObject&    owner = getOwner();
        MeshComponent* pMesh = owner.getComponent<MeshComponent>();
        if ( pMesh == nullptr || _listVertex.empty() )
            return false;
        // 스켈레탈 메시는 캐릭터 몸이다 — 천 메시로 덮어쓰지 않는다(천 오브젝트를 캐릭터의 자식으로 두고 거기에 메시 컴포넌트를 둔다).
        if ( owner.getComponent<SkeletalMeshComponent>() == pMesh )
        {
            if ( _bSkeletalMeshErrorReported == SW_FALSE )
                SW_LOG_ERROR_ID( "ClothComponent.ClothWouldReplaceSkeletal", "Cloth would replace the skeletal mesh of '%#' - put the cloth on a child object with its own mesh component", owner.getName().c_str() );
            _bSkeletalMeshErrorReported = SW_TRUE;
            return false;
        }
        _bSkeletalMeshErrorReported = SW_FALSE;
        const float4x4 worldToLocal = pMesh->getWorldMatrix().inverse();
        const bool     bOwnMesh     = _renderMesh != nullptr && pMesh->getRawMesh() == _renderMesh.get();
        if ( bOwnMesh && isRenderPositionCurrent( worldToLocal ) )
            return false; // 잠든 천 · LOD 로 내린 천의 쉬는 격자 — 같은 정점을 다시 올리지 않는다
        const size_t vertexCount   = static_cast<size_t>( _columnCount ) * _rowCount;
        const bool   bGridMismatch = _columnCount < 2 || _rowCount < 2 || _listVertex.size() != vertexCount;
        if ( bGridMismatch )
        {
            SW_LOG_ERROR_ID( "ClothComponent.ClothVerticesDoNot", "Cloth vertices (%#) do not match the %# x %# grid - the cloth mesh is not updated", static_cast<uint64>( _listVertex.size() ), _columnCount, _rowCount );
            return false;
        }
        // 메시는 한 번 만든다. 렌더 스냅샷은 정점 벌을 붙들므로 정점을 바꿔도 앞 프레임이 읽는 값은 그대로다.
        // 인덱스는 만들 때 한 번만 준다 — 정점 수가 같아도 열 수가 다르면 위상이 다르다.
        const bool bNewMesh = bOwnMesh == false || _renderColumnCount != _columnCount || _renderMesh->getVertexCount() != vertexCount * 2;
        if ( bNewMesh )
        {
            _renderMesh = Mesh::create( MeshCPUAccess::Keep );
            _renderMesh->enableGPUNormalRebuild(); // 노멀 · 탄젠트는 모프 컴퓨트가 구한다
            _renderColumnCount = _columnCount;
        }
        _renderInput = make_shared<const ClothRenderInput>( ClothRenderInput{ _listVertex, worldToLocal, _columnCount, _rowCount } );
        outUpdate    = RenderUpdate{ this, pMesh, bNewMesh ? SW_TRUE : SW_FALSE, SW_FALSE };
        return true;
    }

    void ClothComponent::buildRenderMesh( RenderUpdate& inoutUpdate )
    {
        bool bAccepted = false;
        if ( inoutUpdate._bNewMesh == SW_TRUE )
        {
            vector<MeshVertex> listVertex;
            _renderInput->populateVertices( listVertex );
            bAccepted = _renderMesh->setDynamicVertices( std::move( listVertex ), makeRenderIndices() );
        }
        else
        {
            bAccepted = _renderMesh->setDynamicVertices( _renderInput->getRenderVertexCount(), SW_DELEGATE_LAMBDA( Delegate<void( vector<MeshVertex>& )>,
                                                                                                                   [input = _renderInput]( vector<MeshVertex>& outListVertex )
            { input->populateVertices( outListVertex ); } ) );
        }
        inoutUpdate._bBuilt = bAccepted ? SW_TRUE : SW_FALSE;
    }

    void ClothComponent::commitRenderUpdate( const RenderUpdate& update )
    {
        if ( update._bBuilt == SW_FALSE )
            return; // 격자 정점과 그 인덱스라 빈 격자가 아니면 지지 않는다
        if ( update._bNewMesh == SW_TRUE )
            update._pMesh->setMesh( _renderMesh );
        else
            update._pMesh->markMeshGeometryDirty(); // 경계가 바뀌었다
    }

    void ClothComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        if ( _softBody.isValid() )
        {
            IPhysicsScene3D* pScene = physics.findScene3D();
            if ( pScene != nullptr )
                pScene->destroySoftBody( _softBody );
        }
        _softBody              = PhysicsSoftBodyHandle{};
        _appliedIterationCount = 0;
        _bLODSuspended         = SW_FALSE;
        _listVertex.clear();
    }
} // namespace sw
