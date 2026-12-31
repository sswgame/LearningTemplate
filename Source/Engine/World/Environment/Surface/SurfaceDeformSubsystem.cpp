#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/atomic.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SurfaceDeformSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SurfaceDeformSubsystem::PersistentStamp::PersistentStamp()
        : _def{}
        , _point{}
        , _yaw{ 0.0f }
        , _age{ 0.0f }
    {
    }

    SurfaceDeformSubsystem::SurfaceDeformSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _grid{}
        , _persistentStampTable{}
        , _listPendingStamp{}
        , _listTexelByte{}
        , _listDirtyRect{}
        , _texturePath{}
        , _texture{}
        , _depthRange{ 0.0f }
        , _stampCount{ 0 }
        , _rippleCount{ 0 }
    {
    }

    SurfaceDeformSubsystem::~SurfaceDeformSubsystem()
    {
        releaseTexture();
    }

    void SurfaceDeformSubsystem::update( GameSeconds deltaTime )
    {
        if ( _grid.isReady() == false )
            return;
        flushStamps(); // 틱이 낸 도장은 창을 옮기고 메우기 전에 찍는다
        float2 focus;
        if ( tryComputeWindowCenter( _grid.getExtent(), focus ) )
        {
            const float32 halfExtent = _grid.getExtent() * 0.5f;
            const float2  origin     = _grid.getOrigin();
            const float32 limit      = _grid.getExtent() * kRecenterRatio;
            const bool    bAway      = MathUtil::abs( focus._x - ( origin._x + halfExtent ) ) > limit || MathUtil::abs( focus._y - ( origin._y + halfExtent ) ) > limit;
            if ( bAway )
                (void)_grid.recenter( focus._x, focus._y ); // 창 값은 패킷이 프레임마다 makeShaderParams 로 읽는다
        }
        _grid.fill( deltaTime.count() );
        _grid.advanceRipple( deltaTime.count() );
        _persistentStampTable.forEach( [this, deltaTime]( PersistentStamp& held )
        {
            held._age += MathUtil::max( deltaTime.count(), 0.0f );
            _listPendingStamp.push_back( SurfaceDeformGrid::StampCommand{
                held._def, float2{ held._point._x, held._point._z },
                held._yaw, 0.0f, held._def._spinSpeed * held._age
            } );
        } );
        flushStamps();
        uploadTexture();
        // 텍스처 · 창이 바뀌는 곳은 이 함수뿐이다 — 끝에서 환경 칸에 값을 쓴다(렌더 패킷이 읽는다). 텍스처가 아직 없으면 층이 없다.
        SceneEnvironmentSubsystem& environment = _pManager->getSubsystem<SceneEnvironmentSubsystem>();
        if ( _texture.isValid() )
            environment.setSurfaceDeform( SurfaceDeformBinding{ _texture, makeShaderParams() } );
        else
            environment.clearSurfaceDeform();
    }

    void SurfaceDeformSubsystem::onWorldOriginShifted( const float3& delta )
    {
        flushStamps(); // 모아 둔 자리는 옮기기 전 좌표다
        _grid.applyWorldOffset( delta._x, delta._z );
        _persistentStampTable.forEach( [&delta]( PersistentStamp& held )
        { held._point += delta; } );
    }

    void SurfaceDeformSubsystem::onSceneCleared()
    {
        _pManager->getSubsystem<SceneEnvironmentSubsystem>().clearSurfaceDeform(); // 놓을 텍스처를 칸이 쥐고 있지 않게 먼저 비운다
        releaseTexture();
        _grid = SurfaceDeformGrid{};
        _listPendingStamp.clear();
        _persistentStampTable.clear();
        _depthRange  = 0.0f;
        _stampCount  = 0;
        _rippleCount = 0;
    }

    span<const utf8* const> SurfaceDeformSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { SceneEnvironmentSubsystem::kSubsystemName };
        return kArrDependency;
    }

    void SurfaceDeformSubsystem::stamp( const SurfaceStampDef& def, const float3& point, float32 yaw )
    {
        if ( def.isSet() == false || ensureGrid( point ) == false )
            return;
        _listPendingStamp.push_back( SurfaceDeformGrid::StampCommand{
            def, float2{ point._x, point._z },
            yaw, 0.0f, 0.0f
        } );
        ++_stampCount;
    }

    void SurfaceDeformSubsystem::applySegmentStamp( const SurfaceStampDef& def, const float3& from, const float3& to )
    {
        const float32 length = float3::getHorizontalDistance( from, to );
        if ( length <= 0.0f )
        {
            stamp( def, to, 0.0f );
            return;
        }
        if ( def.isSet() == false || ensureGrid( to ) == false )
            return;
        const float2 center{ ( from._x + to._x ) * 0.5f, ( from._z + to._z ) * 0.5f };
        _listPendingStamp.push_back( SurfaceDeformGrid::StampCommand{ def, center, OrientationUtil::computeYaw( to - from ), length, 0.0f } );
        ++_stampCount;
    }

    SurfaceStampHandle SurfaceDeformSubsystem::addPersistentStamp( const SurfaceStampDef& def, const float3& point, float32 yaw )
    {
        if ( def.isSet() == false || ensureGrid( point ) == false )
            return SurfaceStampHandle{};
        PersistentStamp held{};
        held._def                       = def;
        held._point                     = point;
        held._yaw                       = yaw;
        const SurfaceStampHandle handle = _persistentStampTable.insert( held );
        _listPendingStamp.push_back( SurfaceDeformGrid::StampCommand{
            def, float2{ point._x, point._z },
            yaw, 0.0f, 0.0f
        } );
        ++_stampCount;
        return handle;
    }

    bool SurfaceDeformSubsystem::movePersistentStamp( SurfaceStampHandle handle, const float3& point, float32 yaw )
    {
        PersistentStamp* const pHeld = _persistentStampTable.find( handle );
        if ( pHeld == nullptr )
            return false;
        pHeld->_point = point;
        pHeld->_yaw   = yaw;
        return true;
    }

    void SurfaceDeformSubsystem::removePersistentStamp( SurfaceStampHandle handle )
    {
        _persistentStampTable.erase( handle );
    }

    bool SurfaceDeformSubsystem::applyWetPrint( const float3& point, float32 yaw, const float2& size, float32 wetness, float32 drySpeed )
    {
        if ( wetness <= 0.0f || ensureGrid( point ) == false )
            return false;
        _grid.applyWetPrint( point._x, point._z, yaw, size, wetness, drySpeed );
        return true;
    }

    void SurfaceDeformSubsystem::applyRipple( const SurfaceRippleDef& def, const float3& point )
    {
        if ( def.isSet() == false || ensureGrid( point ) == false )
            return;
        // 누른 칸이 없는 물결(창 밖 · 물결을 끈 표)은 세지 않는다 — 감시 값이 보이는 고리 수와 같다.
        if ( _grid.applyRipple( def, point._x, point._z ) )
            ++_rippleCount;
    }

    uint32 SurfaceDeformSubsystem::getPersistentStampCount() const
    {
        return _persistentStampTable.size();
    }

    float4 SurfaceDeformSubsystem::makeShaderParams() const
    {
        if ( _grid.isReady() == false )
            return float4{ 0.0f, 0.0f, 0.0f, 0.0f };
        const float2 origin = _grid.getOrigin();
        return float4{ origin._x, origin._y, 1.0f / _grid.getExtent(), _depthRange };
    }

    bool SurfaceDeformSubsystem::ensureGrid( const float3& point )
    {
        // 변형은 보이는 것만이다 — 그리는 것이 없는 전용 서버는 격자를 두지 않는다.
        if ( build::kWithClientCode == false )
            return false;
        if ( _grid.isReady() )
            return true;
        const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
        if ( pTable == nullptr )
            return false; // 표를 읽지 못한 까닭은 findDefault 가 남겼다
        // 창은 카메라 앞이다. 카메라가 없는 씬(헤드리스 테스트)은 처음 찍은 자리를 창 가운데에 둔다 — 그 뒤로 카메라가 생기면 따라간다.
        float2 focus;
        if ( tryComputeWindowCenter( pTable->_deformExtent, focus ) == false )
            focus = float2{ point._x, point._z };
        _grid.reset( pTable->_deformResolution, pTable->_deformExtent, focus._x, focus._y );
        _grid.setStoreByteBudget( pTable->_deformStoreByteCount );
        _grid.setRippleMedium( pTable->_rippleSpeed, pTable->_rippleDamping );
        _depthRange = pTable->_deformDepthRange;
        return true;
    }

    bool SurfaceDeformSubsystem::tryComputeWindowCenter( float32 extent, float2& outFocus ) const
    {
        float3 position;
        float3 forward;
        if ( _pManager->getViews().tryGetPose( position, forward ) == false )
            return false;
        // 땅을 내려다보는 카메라는 앞의 수평 성분이 작다 — 수평 방향만 쓰고 길이는 창 너비로 정한다.
        const float32 flatLength = float3::getHorizontalDistance( float3{}, forward );
        const float32 ahead      = extent * kFocusAheadRatio;
        const float32 scale      = flatLength > MathUtil::kLooseEpsilon ? ahead / flatLength : 0.0f;
        outFocus                 = float2{ position._x + forward._x * scale, position._z + forward._z * scale };
        return true;
    }

    void SurfaceDeformSubsystem::flushStamps() const
    {
        if ( _listPendingStamp.empty() )
            return;
        _grid.applyStamps( span<const SurfaceDeformGrid::StampCommand>( _listPendingStamp ) );
        _listPendingStamp.clear();
    }

    void SurfaceDeformSubsystem::uploadTexture()
    {
        AssetManager* pAssets = _pManager->getSceneEngineSubsystems()._pAssetManager;
        if ( pAssets == nullptr || _grid.hasDirtyRect() == false )
            return;
        TextureCache& cache      = pAssets->getAssetCache<TextureCache>();
        const uint32  resolution = _grid.getResolution();
        if ( _texturePath.empty() )
        {
            const SurfaceDeformGrid::TexelRect full{ 0, 0, resolution, resolution };
            _grid.writeTexels( full, _depthRange, _listTexelByte );
            string path = cache.makeUniqueCPUTexturePath( "surface/deform" ); // 매니저마다 다른 경로(에디터 미리보기 씬과 게임 씬이 한 캐시를 나눈다)
            if ( cache.createCPUTexture( path, resolution, resolution, _listTexelByte ) == false )
            {
                SW_LOG_ERROR_ID( "Surface.DeformTextureFailed", "Surface deform texture '%#' (%#x%#) could not be created", path.c_str(), resolution, resolution );
                return;
            }
            _texture     = cache.request( path, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream ); // CPU 텍스처는 읽을 파일이 없어 업로드 단계만 있다 — 렌더 스레드가 올린다
            _texturePath = std::move( path );
            _grid.clearDirtyRect();
            return;
        }
        _grid.collectDirtyRects( _listDirtyRect );
        for ( const SurfaceDeformGrid::TexelRect& dirty : _listDirtyRect )
        {
            _grid.writeTexels( dirty, _depthRange, _listTexelByte );
            cache.requestRegionUpdate( _texturePath, dirty._minX, dirty._minZ, dirty.getWidth(), dirty.getHeight(), _listTexelByte );
        }
        _grid.clearDirtyRect();
    }

    void SurfaceDeformSubsystem::releaseTexture()
    {
        if ( _texturePath.empty() )
            return;
        AssetManager* pAssets = _pManager->getSceneEngineSubsystems()._pAssetManager;
        if ( pAssets != nullptr )
            pAssets->getAssetCache<TextureCache>().releaseCPUTexture( _texturePath );
        _texture = TextureHandle{};
        _texturePath.clear();
    }
} // namespace sw
