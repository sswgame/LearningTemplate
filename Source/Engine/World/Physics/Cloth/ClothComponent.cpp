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
        /** @brief 격자 점 하나를 나눠 쓰는 그리는 정점의 수입니다(앞 · 뒷면). */
        constexpr size_t kClothSideCount = 2;
    } // namespace

    ClothComponent::ClothComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _listVertex{}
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
        // 밑으로 갈수록 밑단 폭 배율까지 넓어지고, 프릴은 깊이가 아래로 제곱으로 커진다(윗변은 허리 · 봉에 고르게 걸린다).
        const float32 down       = static_cast<float32>( row ) / static_cast<float32>( _rowCount - 1 );
        const float32 across     = static_cast<float32>( column ) / static_cast<float32>( _columnCount - 1 );
        const float32 widthScale = MathUtil::lerp( 1.0f, _bottomWidthScale, down );
        const float32 wave       = _waveDepth * down * down * MathUtil::sin( MathUtil::kTwoPi * static_cast<float32>( _waveCount ) * across );
        const float32 y          = -static_cast<float32>( row ) * stepY;
        if ( _wrapDegree <= 0.0f )
            return float3{ ( static_cast<float32>( column ) * stepX - _width * 0.5f ) * widthScale, y, wave };
        // 폭이 호의 길이다 — 가운데 열이 +Z(앞면이 보는 쪽)에 서고 양 끝이 뒤에서 만난다.
        const float32 wrap   = MathUtil::toRadian( _wrapDegree );
        const float32 angle  = ( across - 0.5f ) * wrap;
        const float32 radius = _width * widthScale / wrap + wave;
        return float3{ MathUtil::sin( angle ) * radius, y, MathUtil::cos( angle ) * radius * _wrapDepthScale };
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
            // 정한 본이 없다 — 오브젝트 자세로 대신 걸면 엉뚱한 자리에서 흔들린다. 천을 내리고 한 번 알린다(외형을 입기 전이면 본이 아직 없을 뿐이라 알리지 않고 기다린다).
            const SkeletalMeshComponent* const pSkeletal         = findSkeletalMesh();
            const bool                         bAwaitingSkeleton = pSkeletal != nullptr && pSkeletal->hasDataSkeleton() == false;
            if ( bAwaitingSkeleton )
            {
                releasePhysics( physics );
                return;
            }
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

    vector<MeshVertex> ClothComponent::makeFirstVertices( const float4x4& worldToLocal ) const
    {
        const float32 uStep     = 1.0f / static_cast<float32>( _columnCount - 1 );
        const float32 vStep     = 1.0f / static_cast<float32>( _rowCount - 1 );
        const uint32  gridCount = static_cast<uint32>( _listVertex.size() );
        // 노멀 · 탄젠트 방향은 모프 컴퓨트가 삼각형 감김에서 구한다. 여기의 값은 쉬는 격자의 것이고 첫 기하의 자리 값일 뿐이다.
        // 컴퓨트가 구하지 않는 탄젠트 w 는 감김과 UV 만으로 정해진다: u 는 오른쪽 · v 는 아래로 늘어 앞면은 +, 뒷면은 − 이고, 앞 · 뒷면이 한 자리에 있어 모든 정점이 이음매다.
        // 적어 두면 메시가 `computeTangents`(정렬 · 면마다 acos)를 돌리지 않는다.
        vector<MeshVertex> listVertex;
        listVertex.reserve( static_cast<size_t>( gridCount ) * kClothSideCount );
        for ( const float32 side : { 1.0f, -1.0f } )
        {
            for ( uint32 index = 0; index < gridCount; ++index )
            {
                const float2 uv{ static_cast<float32>( index % _columnCount ) * uStep, static_cast<float32>( index / _columnCount ) * vStep };
                MeshVertex   vertex = MeshVertex::make( float3::transform( _listVertex[index], worldToLocal ), float3{ 0.0f, 0.0f, side }, uv );
                vertex.setTangent( float3{ 1.0f, 0.0f, 0.0f } );
                vertex._arrTangent[3] = MeshVertex::makeSeamTangentW( side, MeshVertex::kSeamEdgeMaskAll );
                listVertex.push_back( vertex );
            }
        }
        return listVertex;
    }

    void ClothComponent::runFrameEndBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count )
    {
        // 차례: 천마다 준비 → 정점 읽기와 메시 갱신을 천끼리 나눠 돌리기 → 메시 컴포넌트에 걸기(목록 순).
        const IPhysicsScene3D* const pScene = context.getPhysics().findScene3D();
        vector<RenderUpdate>         listUpdate;
        listUpdate.reserve( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            ClothComponent& cloth = *static_cast<ClothComponent*>( ppComponent[index] );
            // LOD 로 내린 천은 쉬는 격자를 그린다(`onPhysicsFrameBegin` 이 채웠다). 그 밖에 소프트 바디가 없는 천은 읽을 정점이 없다.
            const bool bHasBody = pScene != nullptr && cloth._softBody.isValid();
            if ( bHasBody || cloth._bLODSuspended == SW_TRUE )
                listUpdate.push_back( cloth.prepareRenderUpdate() );
        }
        // 천마다 태스크를 내면 워커 깨우기가 천 수만큼 되풀이되고 정점 읽기가 게임 스레드에 남는다 — 병렬 for 한 번이 한 번만 깨운다.
        // 작업자는 제 칸의 천 하나만 만진다. 읽는 것은 스텝이 끝난 그 천의 소프트 바디(읽기 잠금)와 격자 값, 쓰는 것은 그 천의 정점 · 메시 · 칸의 결과다. 공유 쓰기는 없다.
        EngineThreadAccess::parallelFor( span<RenderUpdate>( listUpdate ), ParallelSchedule::byCost(),
                                         [pScene]( uint32 /*updateIndex*/, RenderUpdate& update )
        {
            ClothComponent& cloth = *update._pCloth;
            if ( cloth._bLODSuspended == SW_FALSE )
                (void)pScene->tryGetSoftBodyVertices( cloth._softBody, cloth._listVertex );
            cloth.buildRenderMesh( update );
        } );
        for ( const RenderUpdate& update : listUpdate )
        {
            update._pCloth->commitRenderUpdate( update );
        }
    }

    bool ClothComponent::isRenderPositionCurrent( const float4x4& worldToLocal ) const
    {
        const MeshDynamicVertices* const pVertices = _renderMesh->getDynamicVertices().get();
        if ( pVertices == nullptr || _renderMesh->getVertexCount() != _listVertex.size() * kClothSideCount )
            return false;
        for ( size_t index = 0; index < _listVertex.size(); ++index )
        {
            if ( float3::transform( _listVertex[index], worldToLocal ) != pVertices->getVertexPosition( index ) )
                return false; // 움직이는 천은 고정 정점 다음에서 바로 끝난다
        }
        return true;
    }

    void ClothComponent::updateRenderMesh()
    {
        RenderUpdate update = prepareRenderUpdate();
        buildRenderMesh( update );
        commitRenderUpdate( update );
    }

    ClothComponent::RenderUpdate ClothComponent::prepareRenderUpdate()
    {
        RenderUpdate update;
        update._pCloth       = this;
        GameObject&    owner = getOwner();
        MeshComponent* pMesh = owner.getComponent<MeshComponent>();
        if ( pMesh == nullptr )
            return update;
        // 스켈레탈 메시는 캐릭터 몸이다 — 천 메시로 덮어쓰지 않는다(천 오브젝트를 캐릭터의 자식으로 두고 거기에 메시 컴포넌트를 둔다).
        if ( owner.getComponent<SkeletalMeshComponent>() == pMesh )
        {
            if ( _bSkeletalMeshErrorReported == SW_FALSE )
                SW_LOG_ERROR_ID( "ClothComponent.ClothWouldReplaceSkeletal", "Cloth would replace the skeletal mesh of '%#' - put the cloth on a child object with its own mesh component", owner.getName().c_str() );
            _bSkeletalMeshErrorReported = SW_TRUE;
            return update;
        }
        _bSkeletalMeshErrorReported = SW_FALSE;
        update._pMesh               = pMesh;
        update._worldToLocal        = pMesh->getWorldMatrix().inverse();
        // 메시는 한 번 만든다. 렌더 스냅샷은 정점 벌을 붙들므로 정점을 바꿔도 앞 프레임이 읽는 값은 그대로다.
        // 인덱스는 만들 때 한 번만 준다 — 정점 수가 같아도 열 수가 다르면 위상이 다르다.
        const size_t vertexCount = static_cast<size_t>( _columnCount ) * _rowCount;
        const bool   bOwnMesh    = _renderMesh != nullptr && pMesh->getRawMesh() == _renderMesh.get();
        const bool   bNewMesh    = bOwnMesh == false || _renderColumnCount != _columnCount || _renderMesh->getVertexCount() != vertexCount * kClothSideCount;
        if ( bNewMesh )
        {
            update._newMesh = Mesh::create( MeshCPUAccess::Keep );
            update._newMesh->enableGPUNormalRebuild(); // 노멀 · 탄젠트는 모프 컴퓨트가 구한다
        }
        return update;
    }

    void ClothComponent::buildRenderMesh( RenderUpdate& inoutUpdate ) const
    {
        if ( inoutUpdate._pMesh == nullptr || _listVertex.empty() )
            return;
        const size_t vertexCount   = static_cast<size_t>( _columnCount ) * _rowCount;
        const bool   bGridMismatch = _columnCount < 2 || _rowCount < 2 || _listVertex.size() != vertexCount;
        if ( bGridMismatch )
        {
            SW_LOG_ERROR_ID( "ClothComponent.ClothVerticesDoNot", "Cloth vertices (%#) do not match the %# x %# grid - the cloth mesh is not updated", static_cast<uint64>( _listVertex.size() ), _columnCount, _rowCount );
            return;
        }
        // 뒤 갱신은 격자 위치만 넣는다 — 메시 공간의 앞 · 뒷면 정점으로 펴는 일은 모프 컴퓨트가 한다. 잠든 천 · LOD 로 내린 천의 쉬는 격자는 같은 정점을 다시 올리지 않는다.
        const float4x4& worldToLocal = inoutUpdate._worldToLocal;
        bool            bAccepted    = false;
        if ( inoutUpdate._newMesh != nullptr )
            bAccepted = inoutUpdate._newMesh->setDynamicVertices( makeFirstVertices( worldToLocal ), makeRenderIndices() );
        else if ( isRenderPositionCurrent( worldToLocal ) == false )
            bAccepted = _renderMesh->setDynamicPositions( _listVertex, worldToLocal );
        inoutUpdate._bBuilt = bAccepted ? SW_TRUE : SW_FALSE;
    }

    void ClothComponent::commitRenderUpdate( const RenderUpdate& update )
    {
        if ( update._bBuilt == SW_FALSE )
            return; // 메시 컴포넌트가 없거나 정점이 그대로다
        if ( update._newMesh == nullptr )
        {
            update._pMesh->markMeshGeometryDirty(); // 경계가 바뀌었다
            return;
        }
        _renderMesh        = update._newMesh;
        _renderColumnCount = _columnCount;
        update._pMesh->setMesh( _renderMesh );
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
