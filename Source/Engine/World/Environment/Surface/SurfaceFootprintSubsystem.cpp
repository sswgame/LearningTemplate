#include "pch.h"

#include "Engine/World/Environment/Surface/SurfaceFootprintSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    uint32 SurfaceFootprintSubsystem::FootstepRecord::getCount( const hashed_string& type ) const
    {
        const TypeStats* pNote = findType( type );
        return pNote != nullptr ? pNote->_count : 0;
    }

    const SurfaceFootprintSubsystem::FootstepRecord::TypeStats* SurfaceFootprintSubsystem::FootstepRecord::findType( const hashed_string& type ) const
    {
        const auto found = _mapType.find( type );
        return found != _mapType.end() ? &found->second : nullptr;
    }

    void SurfaceFootprintSubsystem::FootstepRecord::record( const hashed_string& type, const SurfaceReactionDef& step, bool bWet )
    {
        TypeStats& note = _mapType[type];
        ++note._count;
        note._lastSound  = step._sound;
        note._lastEffect = step._effect.isSet() ? step._effect.get() : string{};
        note._bLastWet   = bWet ? SW_TRUE : SW_FALSE;
        _lastType        = type;
    }

    SW_SCENE_SUBSYSTEM( SurfaceFootprintSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SurfaceFootprintSubsystem::SurfaceFootprintSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _sceneRecord{}
        , _mapObjectRecord{}
        , _mapWetFeet{}
        , _placedCount{ 0 }
        , _wetPrintCount{ 0 }
    {
    }

    void SurfaceFootprintSubsystem::onSceneCleared()
    {
        _sceneRecord = FootstepRecord{};
        _mapObjectRecord.clear();
        _mapWetFeet.clear();
        _placedCount   = 0;
        _wetPrintCount = 0;
    }

    void SurfaceFootprintSubsystem::onObjectsDestroyed( span<const uint64> listObjectID )
    {
        for ( const uint64 objectID : listObjectID )
        {
            _mapObjectRecord.erase( objectID );
            _mapWetFeet.erase( objectID );
        }
    }

    const SurfaceReactionDef& SurfaceFootprintSubsystem::addFootstep( const SurfaceSample& sample, const SurfaceTypeCatalog& table, float32 yaw, uint64 ownerObjectID )
    {
        SW_ASSERT( sample._pType != nullptr ); // 질의가 성공한 표본만 온다(`SurfaceSample::resolveHit`)
        const SurfaceTypeDef&           type = *sample._pType;
        static const SurfaceReactionDef kNoReaction{}; // 맞는 줄이 없는 발걸음 — 세기만 오르고 아무것도 내지 않는다
        static const TagContainer       kNoTags{};
        const bool                      bGroundWet = sample._wetness >= table._wetThreshold;
        const SurfaceReactionDef*       pFound     = type.findReaction( SurfaceEvent::Footstep, bGroundWet, kNoTags, SurfaceContact{} );
        const SurfaceReactionDef&       step       = pFound != nullptr ? *pFound : kNoReaction;
        const bool                      bWet       = step._bWet;
        _sceneRecord.record( type._name, step, bWet );
        if ( ownerObjectID != 0 )
            _mapObjectRecord[ownerObjectID].record( type._name, step, bWet );

        SurfaceDeformSubsystem& deform    = _pManager->getSubsystem<SurfaceDeformSubsystem>();
        const uint32            stampedBy = deform.getStampCount();
        deform.stamp( step._footprint, sample._point, yaw );
        // 찍지 못한 발걸음(전용 서버 · 빈 도장)은 세지 않는다 — 감시 값이 보이는 자국 수와 같다.
        if ( deform.getStampCount() != stampedBy )
            ++_placedCount;
        // 물을 디딘 발은 수면에 고리를 낸다(물 종류의 반응 줄 — 맞은 점은 바닥이지만 물결은 x · z 만 본다). 빈 물결이면 아무것도 하지 않는다.
        deform.applyRipple( step._ripple, sample._point );
        // 젖은 땅(비)에서는 젖은 자국이 보이지 않는다 — 젖은 발은 마른 땅에서만 자국을 남긴다.
        updateWetFeet( table, step, bGroundWet, sample._point, yaw, ownerObjectID );
        if ( build::kWithClientCode && step._sound.empty() == false )
            playSound( step._sound, sample._point, ownerObjectID != 0 ? _pManager->findGameObjectByID( ownerObjectID ) : nullptr ); // 소리는 들리는 것뿐이다
        return step;                                                                                                                // 반응은 표 안에 있다 — 부르는 쪽이 표를 쥔 동안만 쓴다
    }

    const SurfaceFootprintSubsystem::FootstepRecord* SurfaceFootprintSubsystem::findObjectRecord( uint64 objectID ) const
    {
        const auto found = _mapObjectRecord.find( objectID );
        return found != _mapObjectRecord.end() ? &found->second : nullptr;
    }

    void SurfaceFootprintSubsystem::updateWetFeet( const SurfaceTypeCatalog& table, const SurfaceReactionDef& step, bool bGroundWet, const float3& point, float32 yaw, uint64 ownerObjectID )
    {
        if ( ownerObjectID == 0 )
            return;
        if ( step._feetWetness > 0.0f )
        {
            WetFeetState& feet   = _mapWetFeet[ownerObjectID];
            feet._remainingSteps = table._wetFeetSteps;
            feet._wetness        = step._feetWetness;
            return;
        }
        const auto found = _mapWetFeet.find( ownerObjectID );
        if ( found == _mapWetFeet.end() )
            return;
        WetFeetState& feet = found->second;
        // 걸음마다 옅어진다 — 첫 자국이 가장 젖고 마지막 자국은 1 / _wetFeetSteps 만큼이다.
        const float32 strength = table._wetFeetSteps > 0 ? feet._wetness * static_cast<float32>( feet._remainingSteps ) / static_cast<float32>( table._wetFeetSteps ) : 0.0f;
        if ( bGroundWet == false && _pManager->getSubsystem<SurfaceDeformSubsystem>().applyWetPrint( point, yaw, table._wetPrintSize, strength, table._wetPrintDrySpeed ) )
            ++_wetPrintCount;
        if ( feet._remainingSteps <= 1 )
            _mapWetFeet.erase( found );
        else
            --feet._remainingSteps;
    }

    void SurfaceFootprintSubsystem::playSound( const hashed_string& sound, const float3& point, const GameObject* pSource ) const
    {
        ISoundPlayer* pSound = ISubsystemLocator::findSubsystemFrom<ISoundPlayer>( _pManager->getSceneEngineSubsystems()._pEngineSubsystems );
        if ( pSound != nullptr )
            (void)pSound->postEvent( PostEventDesc{ sound, point, nullptr, pSource } );
    }
} // namespace sw
