#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Environment/SceneEnvironmentSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceDeformBinding.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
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
        , _pLayer{}
        , _persistentStampTable{}
        , _stampCount{ 0 }
        , _rippleCount{ 0 }
    {
    }

    SurfaceDeformSubsystem::~SurfaceDeformSubsystem() = default;

    void SurfaceDeformSubsystem::update( GameSeconds deltaTime )
    {
        if ( _pLayer == nullptr )
            return;
        const float32 extent = _pLayer->getDesc()._extent;
        float2        focus;
        if ( tryComputeWindowCenter( extent, focus ) )
        {
            const float2  center = _pLayer->getWindowCenter();
            const float32 limit  = extent * kRecenterRatio;
            if ( MathUtil::abs( focus._x - center._x ) > limit || MathUtil::abs( focus._y - center._y ) > limit )
                _pLayer->moveWindow( focus );
        }
        vector<SurfaceDeformLayer::StampCommand> listHeld;
        _persistentStampTable.forEach( [&listHeld, deltaTime]( PersistentStamp& held )
        {
            held._age += MathUtil::max( deltaTime.count(), 0.0f );
            listHeld.push_back( SurfaceDeformLayer::StampCommand{
                held._def, float2{ held._point._x, held._point._z },
                held._yaw, 0.0f, held._def._spinSpeed * held._age
            } );
        } );
        const uint64 frameSerial = _pLayer->publishFrame( deltaTime.count(), listHeld );
        // 층을 거는 곳은 이 함수뿐이다 — 끝에서 환경 칸에 값을 쓴다(렌더 패킷이 읽는다).
        _pManager->getSubsystem<SceneEnvironmentSubsystem>().setSurfaceDeform( SurfaceDeformBinding{ _pLayer, frameSerial } );
    }

    void SurfaceDeformSubsystem::onWorldOriginShifted( const float3& delta )
    {
        if ( _pLayer != nullptr )
            _pLayer->applyWorldOffset( delta._x, delta._z );
        _persistentStampTable.forEach( [&delta]( PersistentStamp& held )
        { held._point += delta; } );
    }

    void SurfaceDeformSubsystem::onSceneCleared()
    {
        _pManager->getSubsystem<SceneEnvironmentSubsystem>().clearSurfaceDeform();
        _pLayer.reset(); // 그리는 중인 패킷이 마지막 참조를 놓을 때 GPU 자원이 내려간다
        _persistentStampTable.clear();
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
        if ( def.isSet() == false || ensureLayer( point ) == false )
            return;
        _pLayer->stamp( SurfaceDeformLayer::StampCommand{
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
        if ( def.isSet() == false || ensureLayer( to ) == false )
            return;
        const float2 center{ ( from._x + to._x ) * 0.5f, ( from._z + to._z ) * 0.5f };
        _pLayer->stamp( SurfaceDeformLayer::StampCommand{ def, center, OrientationUtil::computeYaw( to - from ), length, 0.0f } );
        ++_stampCount;
    }

    SurfaceStampHandle SurfaceDeformSubsystem::addPersistentStamp( const SurfaceStampDef& def, const float3& point, float32 yaw )
    {
        if ( def.isSet() == false || ensureLayer( point ) == false )
            return SurfaceStampHandle{};
        PersistentStamp held{};
        held._def                       = def;
        held._point                     = point;
        held._yaw                       = yaw;
        const SurfaceStampHandle handle = _persistentStampTable.insert( held );
        _pLayer->stamp( SurfaceDeformLayer::StampCommand{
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
        if ( wetness <= 0.0f || ensureLayer( point ) == false )
            return false;
        return _pLayer->printWet( float2{ point._x, point._z }, yaw, size, wetness, drySpeed );
    }

    void SurfaceDeformSubsystem::applyRipple( const SurfaceRippleDef& def, const float3& point )
    {
        if ( def.isSet() == false || ensureLayer( point ) == false )
            return;
        // 누른 칸이 없는 물결(창 밖 · 물결을 끈 표)은 세지 않는다 — 감시 값이 보이는 고리 수와 같다.
        if ( _pLayer->pressRipple( def, float2{ point._x, point._z } ) )
            ++_rippleCount;
    }

    uint32 SurfaceDeformSubsystem::getPersistentStampCount() const
    {
        return _persistentStampTable.size();
    }

    bool SurfaceDeformSubsystem::ensureLayer( const float3& point )
    {
        // 변형은 보이는 것만이다 — 그리는 것이 없는 전용 서버는 층을 두지 않는다.
        if ( build::kWithClientCode == false )
            return false;
        if ( _pLayer != nullptr )
            return true;
        const SharedAssetRef<SurfaceTypeCatalog> pTable = SurfaceTypeCatalog::findDefault();
        if ( pTable == nullptr )
            return false; // 표를 읽지 못한 까닭은 findDefault 가 남겼다
        // 창은 카메라 앞이다. 카메라가 없는 씬(헤드리스 테스트)은 처음 찍은 자리를 창 가운데에 둔다 — 그 뒤로 카메라가 생기면 따라간다.
        float2 focus;
        if ( tryComputeWindowCenter( pTable->_deformExtent, focus ) == false )
            focus = float2{ point._x, point._z };
        SurfaceDeformLayer::Desc desc;
        desc._resolution      = pTable->_deformResolution;
        desc._extent          = pTable->_deformExtent;
        desc._depthRange      = pTable->_deformDepthRange;
        desc._storeByteBudget = pTable->_deformStoreByteCount;
        desc._rippleSpeed     = pTable->_rippleSpeed;
        desc._rippleDamping   = pTable->_rippleDamping;
        _pLayer               = make_shared<SurfaceDeformLayer>( desc, focus );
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
} // namespace sw
