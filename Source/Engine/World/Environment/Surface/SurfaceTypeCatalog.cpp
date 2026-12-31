#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "shared/surface/surface_deform_math.hlsli"

namespace sw
{
    bool SurfaceTypeCatalog::postLoad( string_view path )
    {
        bool bOk = true;
        if ( _listType.empty() )
        {
            SW_LOG_ERROR_ID( "Surface.TypeTableEmpty", "%#: no surface types in <_listType>", path );
            bOk = false;
        }
        // 칸 · 범위(이동 계수 0..1, 도장 칸 >= 0, 변형 층 크기)는 PROPERTY 가 정본이고 `loadDesc` 가 본다. 여기서는 칸 사이의 규칙만 본다.
        _mapTypeIndex.clear();
        _mapTypeIndex.reserve( _listType.size() );
        for ( size_t typeIndex = 0; typeIndex < _listType.size(); ++typeIndex )
        {
            const SurfaceTypeDef& type = _listType[typeIndex];
            if ( _mapTypeIndex.emplace( type._name, static_cast<uint32>( typeIndex ) ).second == false )
            {
                SW_LOG_ERROR_ID( "Surface.TypeDuplicate", "%#: surface type '%#' appears twice", path, type._name.c_str() );
                bOk = false;
            }
            for ( const SurfaceReactionDef& reaction : type._listReaction )
            {
                if ( reaction._footprint.validate( path, type._name.view() ) == false )
                    bOk = false;
                // 도장 · 발 적시기는 발걸음만, 데칼은 발걸음 · 끌림 · 구름이 아닌 줄만 읽는다 — 다른 사건 줄에 적으면 조용히 버려지는 칸이라 오류다.
                const bool bHasFootField = reaction._footprint.isSet() || reaction._feetWetness > 0.0f;
                if ( reaction._event != SurfaceEvent::Footstep && bHasFootField )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionFootOnlyField", "%#: surface type '%#' reaction '%#' sets _footprint or _feetWetness, which only footstep rows use", path, type._name.c_str(),
                                     reaction._name.c_str() );
                    bOk = false;
                }
                if ( reaction._ripple.validate( path, type._name.view() ) == false )
                    bOk = false;
                // 물결은 한 번 내는 반응(발걸음 · 탄 맞음 · 충돌)만 낸다 — 끌림 · 구름은 반복 소리 줄이라 적어도 내지 않는다.
                const bool bLoopEvent = reaction._event == SurfaceEvent::Slide || reaction._event == SurfaceEvent::Roll;
                if ( bLoopEvent && reaction._ripple.isSet() )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionRippleField", "%#: 표면 '%#' 의 반응 '%#' 가 끌림 · 구름 줄이 내지 않는 물결(_ripple)을 적었습니다", path, type._name.c_str(),
                                     reaction._name.c_str() );
                    bOk = false;
                }
                const bool bDecalEvent = bLoopEvent == false && reaction._event != SurfaceEvent::Footstep;
                if ( reaction._decal.empty() == false && bDecalEvent == false )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionDecalField", "%#: surface type '%#' reaction '%#' sets _decal, which Footstep, Slide and Roll rows do not use", path, type._name.c_str(),
                                     reaction._name.c_str() );
                    bOk = false;
                }
                const SurfaceReactionDef plain{};
                const bool               bHasProjectileField = reaction._result != plain._result || reaction._chance != plain._chance || reaction._minAngle != plain._minAngle ||
                                                               reaction._maxAngle != plain._maxAngle || reaction._minSpeed != plain._minSpeed || reaction._maxSpeed != plain._maxSpeed ||
                                                               reaction._speedScale != plain._speedScale || reaction._penetrationDepth != plain._penetrationDepth ||
                                                               reaction._stickDuration != plain._stickDuration || reaction._maxStuck != plain._maxStuck || reaction._fluidDrag != plain._fluidDrag;
                if ( reaction._event != SurfaceEvent::ProjectileHit && bHasProjectileField )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionProjectileOnlyField", "%#: 표면 '%#' 의 반응 '%#' 가 탄 맞음 줄만 읽는 칸(_result · _chance · 각도 · 속도 등)을 적었습니다", path,
                                     type._name.c_str(), reaction._name.c_str() );
                    bOk = false;
                }
            }
        }
        const bool bWetPrintEmpty = _wetPrintSize._x <= 0.0f || _wetPrintSize._y <= 0.0f;
        if ( bOk && bWetPrintEmpty )
        {
            SW_LOG_ERROR_ID( "Surface.WetPrintSizeMissing", "%#: _wetPrintSize needs a width and a length above 0 (wet prints would cover nothing)", path );
            bOk = false;
        }
        // 물결 속도는 칸 크기에 묶인다 — 풀 수 없는 조합을 줄인 속도로 대신 돌리지 않고 여기서 멈춘다.
        const float32 rippleStepCount =
            shadermath::SurfaceDeformMath::computeRippleStepCount( _deformExtent / static_cast<float32>( _deformResolution ), _rippleSpeed, constant::time::kDefaultFixedStepSeconds );
        if ( bOk && rippleStepCount > shadermath::kSurfaceRippleMaxStepCount )
        {
            SW_LOG_ERROR_ID( "Surface.RippleSpeedUnstable", "%#: _rippleSpeed %# m/s 는 변형 층의 칸 크기(_deformExtent %# m / _deformResolution %#)에서 풀 수 없습니다 — 속도를 낮추거나 칸을 키우세요", path,
                             _rippleSpeed, _deformExtent, _deformResolution );
            bOk = false;
        }
        if ( bOk && findType( _waterType ) == nullptr )
        {
            SW_LOG_ERROR_ID( "Surface.WaterTypeUnknown", "%#: _waterType '%#' is not a surface type of the table", path, _waterType.c_str() );
            bOk = false;
        }
        return bOk;
    }

    void SurfaceTypeCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        // 젖음은 표면 판정이 읽어 서버도 쓴다 — 없으면 첫 `readGroundWetness` 가 게임 스레드에서 묶음을 읽었다.
        if ( _wetnessCollection.isSet() )
            inoutListPath.push_back( _wetnessCollection.get() );
        // 지역 프로필도 서버가 쓴다 — 없으면 그 표면을 처음 밟는 틱이 읽는다(프로필의 동작이 가리키는 프리팹은 프로필이 낸다).
        for ( const SurfaceTypeDef& type : _listType )
        {
            if ( type.hasZoneProfile() )
                inoutListPath.push_back( type._zoneProfile.path() );
        }
        if ( build::kWithClientCode == false )
            return;
        for ( const SurfaceTypeDef& type : _listType )
        {
            for ( const SurfaceReactionDef& reaction : type._listReaction )
            {
                if ( reaction._effect.isSet() )
                    inoutListPath.push_back( reaction._effect.get() );
                if ( reaction._decal.empty() == false )
                    inoutListPath.push_back( reaction._decal.path() );
            }
        }
    }

    const SurfaceTypeDef* SurfaceTypeCatalog::findType( const hashed_string& name ) const
    {
        const auto found = _mapTypeIndex.find( name );
        return found != _mapTypeIndex.end() ? &_listType[found->second] : nullptr;
    }

    SurfaceContact SurfaceContact::make( const float3& velocity, const float3& normal, uint32 seed )
    {
        SurfaceContact contact;
        contact._speed           = velocity.getLength();
        contact._seed            = seed;
        const float32 lengthSize = contact._speed * normal.getLength();
        if ( lengthSize > MathUtil::kEpsilon )
            contact._angle = Radians::fromRadians( MathUtil::acos( MathUtil::abs( velocity.dot( normal ) ) / lengthSize ) ).degrees();
        return contact;
    }

    bool SurfaceReactionDef::matches( SurfaceEvent event, bool bGroundWet, const TagContainer& tags, const SurfaceContact& contact, uint32 rowIndex ) const
    {
        const bool bNeedsWetGround = _bWet && bGroundWet == false;
        if ( _event != event || bNeedsWetGround )
            return false;
        const bool bOutsideAngle = contact._angle < _minAngle.degrees() || contact._angle > _maxAngle.degrees();
        const bool bOutsideSpeed = contact._speed < _minSpeed || ( _maxSpeed > 0.0f && contact._speed > _maxSpeed );
        if ( bOutsideAngle || bOutsideSpeed )
            return false;
        // 줄 번호를 섞어 뽑는다 — 앞 줄에서 떨어진 굴림을 뒷 줄이 그대로 쓰면 뒷 줄의 확률이 적은 값과 달라진다.
        if ( DeterministicRandom32::toUnit24( DeterministicRandom32::deriveSeed( contact._seed, rowIndex ) ) >= _chance )
            return false;
        return ContainerUtil::containsIf( _listRequiredTag, [&tags]( const TagID& tag )
        { return tags.hasTag( tag ) == false; } ) == false;
    }

    const SurfaceReactionDef* SurfaceTypeDef::findReaction( SurfaceEvent event, bool bGroundWet, const TagContainer& tags, const SurfaceContact& contact ) const
    {
        for ( uint32 rowIndex = 0; rowIndex < static_cast<uint32>( _listReaction.size() ); ++rowIndex )
        {
            if ( _listReaction[rowIndex].matches( event, bGroundWet, tags, contact, rowIndex ) )
                return &_listReaction[rowIndex];
        }
        return nullptr;
    }

    const SurfaceTypeDef& SurfaceTypeCatalog::getWaterType() const
    {
        const SurfaceTypeDef* pWater = findType( _waterType );
        SW_LOG_ASSERT( pWater != nullptr, "The surface type table was read without its water type '%#'", _waterType.c_str() );
        return *pWater;
    }

    float32 SurfaceTypeCatalog::readGroundWetness() const
    {
        if ( _bWetnessRequested == false )
        {
            _bWetnessRequested  = true;
            _pWetnessCollection = MaterialParameterCollection::load( AssetID{ _wetnessCollection.get() } ); // 읽지 못하면 받기가 오류를 남긴다
        }
        const float4* pValue = _pWetnessCollection != nullptr ? _pWetnessCollection->findValue( _wetnessParameter ) : nullptr;
        if ( _pWetnessCollection != nullptr && pValue == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "Surface.WetnessParameterMissing", "Surface types: parameter '%#' is not in '%#' - footsteps treat the ground as dry", _wetnessParameter.c_str(),
                                  _wetnessCollection.c_str() );
        }
        return pValue != nullptr ? MathUtil::clamp( pValue->_x, 0.0f, 1.0f ) : 0.0f;
    }

    SharedAssetRef<SurfaceTypeCatalog> SurfaceTypeCatalog::findDefault()
    {
        const string&                      path   = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._surfaceTypes.get();
        SharedAssetRef<SurfaceTypeCatalog> pTable = SharedAssetCache<SurfaceTypeCatalog>::load( path );
        if ( pTable == nullptr )
            SW_LOG_ERROR_ID( "Surface.DefaultTypesCould", "Default surface types '%#' could not be loaded", path.c_str() );
        return pTable;
    }

    /** @brief 표면 종류 표 데이터 파일 종류입니다. */
    SW_SHARED_ASSET_CACHE( SurfaceTypes, SurfaceTypeCatalog, SurfaceTypeCatalog::kAssetType.withLoader( AssetTypeLoader::of<SurfaceTypeCatalog>( MemoryTag::Physics ) ) );
} // namespace sw
