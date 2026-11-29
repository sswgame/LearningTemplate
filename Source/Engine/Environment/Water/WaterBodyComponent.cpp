#include "pch.h"

#include "Engine/Environment/Water/WaterBodyComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Registry/RegistrationSlot.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Environment/Fog/FogSettings.h"
#include "Engine/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/MeshCache.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Physics/PhysicsSubsystem.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Visual/MeshInstanceBatch.h"

namespace sw
{
    namespace
    {
        struct WaterBodyComponentInternal
        {
            /** @brief 걸린 미리보기입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getPreviewSlot, IWaterSurfacePreview, "WaterSurfacePreview" )

                /** @brief 틱마다 쓰는 머티리얼 값 이름입니다. 틱은 워커라 프레임마다 intern 하면 샤드 뮤텍스를 지난다. */
                struct MaterialNames
            {
                hashed_string _waterParams{ "_waterParams" };
                hashed_string _shallowColor{ "_shallowColor" };
                hashed_string _deepColor{ "_deepColor" };
                hashed_string _skyColor{ "_skyColor" };
                hashed_string _waveParams{ "_waveParams" };
            };

            static const MaterialNames& getMaterialNames()
            {
                static const MaterialNames s_names;
                return s_names;
            }

            static const hashed_string& getWaveName( uint32 waveIndex )
            {
                static const hashed_string s_arrName[shaderslot::kGerstnerWaveCount] = { hashed_string( "_wave0" ), hashed_string( "_wave1" ), hashed_string( "_wave2" ),
                                                                                         hashed_string( "_wave3" ) };
                return s_arrName[waveIndex];
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const IWaterSurfacePreview* IWaterSurfacePreview::find()
    {
        return WaterBodyComponentInternal::getPreviewSlot().get();
    }

    bool IWaterSurfacePreview::attach( IWaterSurfacePreview* pPreview )
    {
        return WaterBodyComponentInternal::getPreviewSlot().setLogged( pPreview, "Water surface preview", "WaterSurfacePreview" ) == RegistrationResult::Added;
    }

    void IWaterSurfacePreview::detach( IWaterSurfacePreview* pPreview )
    {
        (void)WaterBodyComponentInternal::getPreviewSlot().reset( pPreview );
    }

    WaterBodyComponent::WaterBodyComponent()
        : _shape{ WaterBodyShape::Lake }
        , _materialPath{}
        , _surfaceKind{}
        , _size{ 64.0f, 64.0f }
        , _cellSize{ 1.0f }
        , _listRiverPoint{}
        , _riverWidth{ 6.0f }
        , _bRiverPathDriven{ false }
        , _listWave{}
        , _flowSpeed{ 0.0f }
        , _flowDirection{}
        , _shallowColor{ 0.349f, 0.701f, 0.701f, 0.35f } // 선형 (0.10, 0.45, 0.45) 을 sRGB 로 적은 값
        , _deepColor{ 0.100f, 0.313f, 0.437f, 0.92f }    // 선형 (0.01, 0.08, 0.16)
        , _skyColor{ 0.55f, 0.70f, 0.85f, 1.0f }
        , _deepDepth{ 4.0f }
        , _foamWidth{ 0.35f }
        , _rippleStrength{ 0.35f }
        , _bUnderwaterFog{ true }
        , _fogColor{ 0.05f, 0.20f, 0.25f, 1.0f }
        , _fogDensity{ 0.15f }
        , _bakedSurface{}
        , _bakedSection{}
        , _material{}
        , _batch{}
        , _pPrimitiveRegistry{ nullptr }
        , _surfaceOrigin{}
        , _waveTime{ 0.0f }
        , _waveAmplitudeScale{ 1.0f }
        , _boundsWaveScale{ 1.0f }
        , _surfaceBoundsRadius{ 0.0f }
        , _bOriginDirty{ false }
        , _bBuiltOnTerrain{ false }
        , _bRebuildQueued{ false }
        , _bReportedBakeMissing{ false }
    {
        setCanEverTick( true );
    }

    WaterBodyComponent::~WaterBodyComponent() = default;

    void WaterBodyComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _pPrimitiveRegistry = &manager.getPrimitiveRegistry();
        if ( isPostLoadPending() == false ) // 로드한 수면은 `onPostLoad` 가 한 번 짓는다(같은 배치의 지형이 등록된 뒤)
            rebuildSurface();
    }

    void WaterBodyComponent::onUnregister( GameObjectManager& manager )
    {
        _batch.reset(); // 소멸자가 레지스트리에서 뺀다
        _material.release();
        _pPrimitiveRegistry = nullptr;
        SceneComponent::onUnregister( manager );
    }

    void WaterBodyComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 늘 틱 뒤에 한 번 짓는다 — 같은 배치에서 지형(높이장)과 강 경로 어댑터(`setRiverPathFromSource`)가 아직이거나 뒤따르면 지금 지은 메시는 버려졌다
        // (waterplay: 지형 없이 한 번 · 강 경로로 또 한 번). 그사이 들어온 다시 만들기 요청은 줄 선 이 한 번에 합쳐진다.
        GameObject*              pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        if ( pManager == nullptr )
        {
            rebuildSurface();
            return;
        }
        if ( _bRebuildQueued )
            return;
        _bRebuildQueued = true;
        pManager->deferPostTickOnComponent( *this, []( WaterBodyComponent& water )
        { water.rebuildSurface(); } );
    }

    void WaterBodyComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        // 지형 없이 지었는데 지금은 이 자리에 지형이 있을 때만 다시 짓는다(지형이 뒤에 생긴 로드 순서). 열린 물은 다시 짓지 않는다.
        if ( pManager == nullptr || _bBuiltOnTerrain || TerrainComponent::findTerrainAt( *pManager, _surfaceOrigin._x, _surfaceOrigin._z ) == nullptr )
            return;
        queueRebuild( *pManager );
    }

    void WaterBodyComponent::onPropertyChanged( hashed_string propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 켜고 끄기는 수면을 바꾸지 않는다. 다시 만들지 않고 빌더가 다시 확인하게만 한다.
        if ( propertyName == getActivePropertyName() )
        {
            if ( _batch != nullptr )
                _batch->markAllEntriesDirty();
            return;
        }
        rebuildSurface();
    }

    void WaterBodyComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        if ( _batch != nullptr )
            _batch->markAllEntriesDirty();
    }

    void WaterBodyComponent::onWorldOriginShifted( const float3& delta )
    {
        _surfaceOrigin += delta;
        if ( _batch != nullptr )
            _batch->setWorld( 0, float4x4::makeTranslation( _surfaceOrigin ) );
        if ( getWorldPosition() == _surfaceOrigin )
            _bOriginDirty.store( false, std::memory_order_relaxed ); // 원점만 옮았다 — 수면 메시는 그대로다
    }

    void WaterBodyComponent::onWorldTransformUpdated()
    {
        SceneComponent::onWorldTransformUpdated();
        // 원점이 실제로 옮겨 갔을 때만 다시 만든다 — 로드 직후 첫 월드 갱신은 같은 자리를 알려 수면을 한 번 더 지었다(지형과 같은 결함).
        if ( _batch != nullptr && getWorldPosition() != _surfaceOrigin )
            _bOriginDirty.store( true, std::memory_order_relaxed );
    }

    void WaterBodyComponent::onTick( TickContext& context )
    {
        SceneComponent::onTick( context );
        if ( SceneEnvironmentSubsystem::isEnvironmentTimeFrozen() == false ) // 결정적 사진은 바람 · 파도 시간을 0 에 멈춘다
            _waveTime += context.getDeltaTime().count();
        // 다시 만들기는 배치를 레지스트리에서 빼고 넣는 구조 변경이다. 틱 뒤로 미룬다(줄 선 것과 합치는 규칙은 `queueRebuild` 와 같다).
        if ( _bOriginDirty.exchange( false, std::memory_order_relaxed ) && _bRebuildQueued == false )
        {
            _bRebuildQueued = true;
            context.deferPostTickOnComponent( *this, []( WaterBodyComponent& water )
            { water.rebuildSurface(); } );
        }
        // 날씨가 진폭 배율을 바꿨으면 바운드만 고친다(메시는 그대로 — 정점 셰이더가 파도를 민다).
        if ( _batch != nullptr && _boundsWaveScale != _waveAmplitudeScale )
        {
            _boundsWaveScale = _waveAmplitudeScale;
            _batch->setBoundsRadius( 0, computeBoundsRadius() );
        }
        writeMaterialValues();
    }

    void WaterBodyComponent::setWaveAmplitudeScale( float32 scale )
    {
        _waveAmplitudeScale = MathUtil::max( scale, 0.0f );
    }

    void WaterBodyComponent::setWaveTime( float32 time )
    {
        _waveTime = time;
        writeMaterialValues();
    }

    void WaterBodyComponent::setRiverPath( const vector<float3>& listPoint, float32 width )
    {
        _listRiverPoint = listPoint;
        _riverWidth     = width;
    }

    void WaterBodyComponent::setRiverPathFromSource( const vector<float3>& listLocalPoint )
    {
        _listRiverPoint   = listLocalPoint;
        _bRiverPathDriven = true;
        // 수면 다시 만들기는 배치를 레지스트리에서 빼고 넣는 구조 변경이다 — 틱 중이면 틱 뒤로 미룬다(onTick 의 원점 갱신과 같은 길).
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
        {
            rebuildSurface();
            return;
        }
        queueRebuild( *pManager );
    }

    void WaterBodyComponent::clearRiverPathSource()
    {
        _bRiverPathDriven = false;
    }

    void WaterBodyComponent::getWaveVectors( float4 ( &outArrWave )[shaderslot::kGerstnerWaveCount] ) const
    {
        for ( uint32 waveIndex = 0; waveIndex < shaderslot::kGerstnerWaveCount; ++waveIndex )
        {
            outArrWave[waveIndex] = waveIndex < _listWave.size() ? _listWave[waveIndex].toVector() : float4{ 0.0f, 1.0f, 0.0f, 0.0f };
            outArrWave[waveIndex]._z *= _waveAmplitudeScale; // 진폭 칸 — 화면과 질의가 같은 배율을 본다
        }
    }

    bool WaterBodyComponent::computeStreamingBounds( AABB& outBox ) const
    {
        const float3 origin = getWorldPosition();
        if ( _shape != WaterBodyShape::River )
        {
            const float3 half{ 0.5f * _size._x, 0.0f, 0.5f * _size._y };
            outBox = AABB{ origin - half, origin + half };
            return true;
        }
        if ( _listRiverPoint.empty() )
            return false;
        const float3 half{ 0.5f * _riverWidth, 0.0f, 0.5f * _riverWidth };
        outBox = AABB::empty();
        for ( const float3& point : _listRiverPoint )
        {
            outBox = outBox.unionWith( AABB{ origin + point - half, origin + point + half } );
        }
        return true;
    }

    float32 WaterBodyComponent::computeBoundsRadius() const
    {
        float32 boundsRadius = _surfaceBoundsRadius;
        for ( const GerstnerWave& wave : _listWave )
        {
            boundsRadius += wave._amplitude * _waveAmplitudeScale * 2.0f;
        }
        return boundsRadius;
    }

    void WaterBodyComponent::writeMaterialValues()
    {
        using Internal = WaterBodyComponentInternal;
        if ( _material.getInstance() == nullptr )
            return;
        float4 arrWave[shaderslot::kGerstnerWaveCount];
        getWaveVectors( arrWave );
        for ( uint32 waveIndex = 0; waveIndex < shaderslot::kGerstnerWaveCount; ++waveIndex )
        {
            _material.setVector( Internal::getWaveName( waveIndex ), arrWave[waveIndex] );
        }
        // x = 파도 시간, y = 깊은 물 깊이, z = 거품 폭, w = 잔물결 세기
        const Internal::MaterialNames& names = Internal::getMaterialNames();
        _material.setVector( names._waterParams, float4{ _waveTime, _deepDepth, _foamWidth, _rippleStrength } );
        // 물 머티리얼의 색 칸은 Vector4 라 패킹이 풀지 않는다. 적은 sRGB 색을 여기서 한 번 푼다(`Color` 의 적는 색 규칙).
        _material.setVector( names._shallowColor, Color::decodeSRGB( _shallowColor ) );
        _material.setVector( names._deepColor, Color::decodeSRGB( _deepColor ) );
        _material.setVector( names._skyColor, Color::decodeSRGB( _skyColor ) );
        // 파도 분산의 중력이다. CPU 수면 질의(WaterWaveMath)와 같은, 설정된 물리 중력 하나를 쓴다.
        _material.setVector( names._waveParams, float4{ PhysicsSubsystem::getConfiguredGravityMagnitude(), 0.0f, 0.0f, 0.0f } );
    }

    void WaterBodyComponent::queueRebuild( GameObjectManager& manager )
    {
        // 사건(원점 이동 · 강 경로 · 지형이 뒤에 생김)마다 한 번이고 매 프레임 일이 아니다 — 서비스로 돌 것이 없어 틱 뒤 큐에 둔다(언리얼도 수면 재생성은 속성 변경 때 한 번).
        if ( _bRebuildQueued )
            return;
        _bRebuildQueued = true;
        manager.executeOrDeferPostTickOnComponent( *this, []( WaterBodyComponent& water )
        { water.rebuildSurface(); } );
    }

    void WaterBodyComponent::rebuildSurface()
    {
        _bRebuildQueued = false;
        SW_PROFILE_SCOPE( "GT.Water.rebuildSurface" );
        _batch.reset();
        // 질의도 이 원점을 쓴다. 물은 움직이지 않는 것으로 보고, 옮기면 다시 만든다(트랜스폼 변경은 onPropertyChanged 로 온다).
        _surfaceOrigin = getWorldPosition();
        if ( _pPrimitiveRegistry == nullptr )
            return;

        shared_ptr<Mesh> mesh = acquireSurfaceMesh();
        if ( mesh == nullptr )
            return;

        _surfaceBoundsRadius = computeSurfaceRadius();
        _boundsWaveScale     = _waveAmplitudeScale;

        // 칸이 비면 엔진 기본 물 머티리얼이다(값의 기준은 엔진 기본 에셋 표).
        const string& materialPath = _materialPath.empty() ? engine::getSubsystem<EngineDefaultAssets>()._waterMaterial.get() : _materialPath.path();
        if ( _material.getInstance() == nullptr )
            (void)_material.acquire( materialPath ); // 못 잡으면 씬 기본 머티리얼로 그린다(경고는 안에서)
        _batch = sw::make_unique<MeshInstanceBatch>( std::move( mesh ), _material.getMaterial(), _material.getInstance(), 1u, ProcessorKind::CPU );
        if ( _bakedSurface.empty() == false )
            _batch->setDrawSection( _bakedSection ); // 씬의 물이 파일 하나를 나눠 쓴다
        _batch->setOwnerComponent( this, _renderFlags );
        _batch->setWorld( 0, float4x4::makeTranslation( _surfaceOrigin ) );
        _batch->setBoundsRadius( 0, computeBoundsRadius() );
        _pPrimitiveRegistry->addInstanceBatch( _batch.get() );
        writeMaterialValues();
    }

    shared_ptr<Mesh> WaterBodyComponent::acquireSurfaceMesh()
    {
        // 구운 깊이는 쿠킹 때의 지형이다 — 지형이 뒤에 서도 다시 짓지 않는다(`onBeginPlay`).
        if ( _bakedSurface.empty() == false )
        {
            _bBuiltOnTerrain = true;
            return MeshCache::acquire( _bakedSurface.path(), MeshCPUAccess::ReleaseAfterUpload ); // 못 읽으면 캐시가 경로마다 한 번 경고한다
        }
        const IWaterSurfacePreview* const pPreview = IWaterSurfacePreview::find();
        if ( pPreview == nullptr )
        {
            if ( _bReportedBakeMissing == false )
            {
                _bReportedBakeMissing = true;
                SW_LOG_ERROR_ID( "WaterBodyComponent.NotBaked", "The water on '%#' has no baked surface and this configuration cannot build one - cook the scene", getOwner() != nullptr ? getOwner()->getName().c_str() : "" );
            }
            return nullptr;
        }
        GameObject*               pOwner   = getOwner();
        const GameObjectManager*  pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        const TerrainComponent*   pTerrain = pManager != nullptr ? TerrainComponent::findTerrainAt( *pManager, _surfaceOrigin._x, _surfaceOrigin._z ) : nullptr;
        const TerrainHeightfield* pField   = pTerrain != nullptr ? &pTerrain->getHeightfield() : nullptr;
        _bBuiltOnTerrain                   = pField != nullptr;
        MeshAssetData data;
        if ( pPreview->buildSurface( *this, _surfaceOrigin, pField, data ) == false )
            return nullptr;
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        if ( mesh->setGeometryWithTangents( std::move( data._listVertex ), std::move( data._listIndex ) ) == false )
            return nullptr; // 까닭은 메시가 남겼다
        return mesh;
    }

    float32 WaterBodyComponent::computeSurfaceRadius() const
    {
        if ( _shape != WaterBodyShape::River )
            return 0.5f * MathUtil::sqrt( _size._x * _size._x + _size._y * _size._y );
        // 띠의 중심은 점 사이 선분 위라 원점에서 가장 먼 중심은 점 하나다.
        float32 radius{ 0.0f };
        for ( const float3& point : _listRiverPoint )
        {
            radius = MathUtil::max( radius, point.getLength() + 0.5f * _riverWidth );
        }
        return radius;
    }

    bool WaterBodyComponent::findRiverBase( float32 worldX, float32 worldZ, float32& outBaseHeight, float2& outDirection ) const
    {
        const float32 localX       = worldX - _surfaceOrigin._x;
        const float32 localZ       = worldZ - _surfaceOrigin._z;
        const float32 halfWidth    = 0.5f * _riverWidth;
        float32       bestDistance = MathUtil::kMaxFloat;
        for ( size_t segment = 0; segment + 1 < _listRiverPoint.size(); ++segment )
        {
            const float3  start = _listRiverPoint[segment];
            const float3  end   = _listRiverPoint[segment + 1];
            const float2  axis{ end._x - start._x, end._z - start._z };
            const float32 lengthSquare = axis.getLengthSquared();
            float32       ratio        = 0.0f;
            if ( lengthSquare > MathUtil::kEpsilon )
                ratio = MathUtil::saturate( ( ( localX - start._x ) * axis._x + ( localZ - start._z ) * axis._y ) / lengthSquare );
            const float32 closestX = start._x + axis._x * ratio;
            const float32 closestZ = start._z + axis._y * ratio;
            const float32 distance = float2{ localX - closestX, localZ - closestZ }.getLength();
            if ( distance < bestDistance )
            {
                bestDistance  = distance;
                outBaseHeight = _surfaceOrigin._y + start._y + ( end._y - start._y ) * ratio;
                outDirection  = lengthSquare > MathUtil::kEpsilon ? axis * ( 1.0f / MathUtil::sqrt( lengthSquare ) ) : float2{};
            }
        }
        return bestDistance <= halfWidth;
    }

    bool WaterBodyComponent::findBaseHeight( float32 worldX, float32 worldZ, float32& outBaseHeight ) const
    {
        if ( _shape == WaterBodyShape::River )
        {
            float2 direction{};
            return findRiverBase( worldX, worldZ, outBaseHeight, direction );
        }
        const bool bInside = MathUtil::abs( worldX - _surfaceOrigin._x ) <= 0.5f * _size._x && MathUtil::abs( worldZ - _surfaceOrigin._z ) <= 0.5f * _size._y;
        outBaseHeight      = _surfaceOrigin._y;
        return bInside;
    }

    bool WaterBodyComponent::containsPosition( float32 worldX, float32 worldZ ) const
    {
        float32 baseHeight{ 0.0f };
        return findBaseHeight( worldX, worldZ, baseHeight );
    }

    bool WaterBodyComponent::computeSurfaceHeight( float32 worldX, float32 worldZ, float32& outHeight, float32 time ) const
    {
        float32 baseHeight{ 0.0f };
        if ( findBaseHeight( worldX, worldZ, baseHeight ) == false )
            return false;
        float4 arrWave[shaderslot::kGerstnerWaveCount];
        getWaveVectors( arrWave );
        outHeight = baseHeight + WaterWaveMath::computeSurfaceHeight( float2{ worldX, worldZ }, time < 0.0f ? _waveTime : time, PhysicsSubsystem::getConfiguredGravityMagnitude(), arrWave );
        return true;
    }

    bool WaterBodyComponent::computeSurfaceNormal( float32 worldX, float32 worldZ, float3& outNormal, float32 time ) const
    {
        float32 baseHeight{ 0.0f };
        if ( findBaseHeight( worldX, worldZ, baseHeight ) == false )
            return false;
        float4 arrWave[shaderslot::kGerstnerWaveCount];
        getWaveVectors( arrWave );
        const float32 waveTime = time < 0.0f ? _waveTime : time;
        float2        origin{};
        const float32 gravity = PhysicsSubsystem::getConfiguredGravityMagnitude();
        (void)WaterWaveMath::computeSurfaceHeight( float2{ worldX, worldZ }, waveTime, gravity, arrWave, 4u, &origin );
        outNormal = WaterWaveMath::computeNormal( origin, waveTime, gravity, arrWave );
        return true;
    }

    bool WaterBodyComponent::computeFlowVelocity( float32 worldX, float32 worldZ, float3& outVelocity ) const
    {
        float32 baseHeight{ 0.0f };
        if ( _shape == WaterBodyShape::River )
        {
            float2 direction{};
            if ( findRiverBase( worldX, worldZ, baseHeight, direction ) == false )
                return false;
            outVelocity = float3{ direction._x, 0.0f, direction._y } * _flowSpeed;
            return true;
        }
        if ( findBaseHeight( worldX, worldZ, baseHeight ) == false )
            return false;
        outVelocity = float3{ MathUtil::cos( _flowDirection.radians() ), 0.0f, MathUtil::sin( _flowDirection.radians() ) } * _flowSpeed;
        return true;
    }

    bool WaterBodyComponent::isUnderwater( const float3& worldPosition, float32& outDepth ) const
    {
        float32 surfaceHeight{ 0.0f };
        if ( computeSurfaceHeight( worldPosition._x, worldPosition._z, surfaceHeight ) == false )
            return false;
        outDepth = surfaceHeight - worldPosition._y;
        return outDepth > 0.0f;
    }

    bool WaterBodyComponent::findUnderwaterFog( const GameObjectManager& manager, const float3& viewPosition, FogSettings& outSettings )
    {
        for ( const WaterBodyComponent* pWater : manager.getComponentRegistry().getAll<WaterBodyComponent>() )
        {
            float32    depth{ 0.0f };
            const bool bNoUnderwaterFog = pWater->isPendingDestroy() || pWater->_bUnderwaterFog == false || pWater->isUnderwater( viewPosition, depth ) == false;
            if ( bNoUnderwaterFog )
                continue;
            const float4 linearColor   = Color::decodeSRGB( pWater->_fogColor ); // 적은 sRGB 를 안개 패스(선형)로 넘기는 자리
            outSettings                = FogSettings{};
            outSettings._color         = float3{ linearColor._x, linearColor._y, linearColor._z };
            outSettings._density       = pWater->_fogDensity;
            outSettings._heightFalloff = 0.0f;
            outSettings._bUnderwater   = true;
            return true;
        }
        return false;
    }

    WaterBodyComponent* WaterBodyComponent::findWaterAt( const GameObjectManager& manager, float32 worldX, float32 worldZ )
    {
        for ( WaterBodyComponent* pWater : manager.getComponentRegistry().getAll<WaterBodyComponent>() )
        {
            if ( pWater->isPendingDestroy() == false && pWater->containsPosition( worldX, worldZ ) )
                return pWater;
        }
        return nullptr;
    }
} // namespace sw
