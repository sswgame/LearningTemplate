#include "pch.h"

#include "Engine/Environment/Surface/SurfaceKindTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool SurfaceKindTable::loadFromAsset( const AssetID& assetID )
    {
        *this = SurfaceKindTable{};
        return finishLoad( assetID.view(), ReflectedXMLFile::loadDesc( assetID, *this ) );
    }

    bool SurfaceKindTable::loadFromDiskFile( const AbsolutePath& diskPath )
    {
        *this = SurfaceKindTable{};
        return finishLoad( diskPath.str(), ReflectedXMLFile::loadDescFromDiskFile( diskPath, *this ) );
    }

    bool SurfaceKindTable::finishLoad( string_view path, bool bRead )
    {
        bool bOk = bRead;
        if ( bOk && _listKind.empty() )
        {
            SW_LOG_ERROR_ID( "Surface.KindTableEmpty", "%#: no surface kinds in <_listKind>", path );
            bOk = false;
        }
        // 칸 · 범위(이동 계수 0..1, 도장 칸 >= 0, 변형 격자 크기)는 PROPERTY 가 정본이고 `loadDesc` 가 본다. 여기서는 칸 사이의 규칙만 본다.
        _mapKindIndex.clear();
        _mapKindIndex.reserve( _listKind.size() );
        for ( size_t kindIndex = 0; kindIndex < _listKind.size(); ++kindIndex )
        {
            const SurfaceKindDef& kind = _listKind[kindIndex];
            if ( _mapKindIndex.emplace( kind._name, static_cast<uint32>( kindIndex ) ).second == false )
            {
                SW_LOG_ERROR_ID( "Surface.KindDuplicate", "%#: surface kind '%#' appears twice", path, kind._name.c_str() );
                bOk = false;
            }
            for ( const SurfaceReactionDef& reaction : kind._listReaction )
            {
                if ( reaction._footprint.validate( path, kind._name.view() ) == false )
                    bOk = false;
                // 도장 · 발 적시기는 발걸음만, 데칼은 탄 맞음 · 충돌만 읽는다 — 다른 사건 줄에 적으면 조용히 버려지는 칸이라 오류다.
                if ( reaction._event != SurfaceEvent::Footstep && ( reaction._footprint.isSet() || reaction._feetWetness > 0.0f ) )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionFootOnlyField", "%#: surface kind '%#' reaction '%#' sets _footprint or _feetWetness, which only footstep rows use", path, kind._name.c_str(),
                                     reaction._name.c_str() );
                    bOk = false;
                }
                if ( reaction._decal.empty() == false && reaction._event != SurfaceEvent::ProjectileHit && reaction._event != SurfaceEvent::Impact )
                {
                    SW_LOG_ERROR_ID( "Surface.ReactionDecalField", "%#: surface kind '%#' reaction '%#' sets _decal, which only ProjectileHit and Impact rows use", path, kind._name.c_str(),
                                     reaction._name.c_str() );
                    bOk = false;
                }
            }
        }
        if ( bOk && ( _wetPrintSize._x <= 0.0f || _wetPrintSize._y <= 0.0f ) )
        {
            SW_LOG_ERROR_ID( "Surface.WetPrintSizeMissing", "%#: _wetPrintSize needs a width and a length above 0 (wet prints would cover nothing)", path );
            bOk = false;
        }
        if ( bOk && findKind( _waterKind ) == nullptr )
        {
            SW_LOG_ERROR_ID( "Surface.WaterKindUnknown", "%#: _waterKind '%#' is not a surface kind of the table", path, _waterKind.c_str() );
            bOk = false;
        }
        if ( bOk == false )
            *this = SurfaceKindTable{};
        return bOk;
    }

    const SurfaceKindDef* SurfaceKindTable::findKind( const hashed_string& name ) const
    {
        const auto found = _mapKindIndex.find( name );
        return found != _mapKindIndex.end() ? &_listKind[found->second] : nullptr;
    }

    bool SurfaceReactionDef::matches( SurfaceEvent event, bool bGroundWet, const TagContainer& tags ) const
    {
        if ( _event != event || ( _bWet && bGroundWet == false ) )
            return false;
        return VectorUtil::containsIf( _listRequiredTag, [&tags]( const TagID& tag )
        { return tags.hasTag( tag ) == false; } ) == false;
    }

    const SurfaceReactionDef* SurfaceKindDef::findReaction( SurfaceEvent event, bool bGroundWet, const TagContainer& tags ) const
    {
        for ( const SurfaceReactionDef& reaction : _listReaction )
        {
            if ( reaction.matches( event, bGroundWet, tags ) )
                return &reaction;
        }
        return nullptr;
    }

    const SurfaceKindDef& SurfaceKindTable::getWaterKind() const
    {
        const SurfaceKindDef* pWater = findKind( _waterKind );
        SW_LOG_ASSERT( pWater != nullptr, "The surface kind table was read without its water kind '%#'", _waterKind.c_str() );
        return *pWater;
    }

    float32 SurfaceKindTable::readGroundWetness() const
    {
        if ( _bWetnessRequested == false )
        {
            _bWetnessRequested  = true;
            _pWetnessCollection = MaterialParameterCollection::acquire( AssetID{ _wetnessCollection.get() } ); // 읽지 못하면 받기가 오류를 남긴다
        }
        const float4* pValue = _pWetnessCollection != nullptr ? _pWetnessCollection->findValue( _wetnessParameter ) : nullptr;
        if ( _pWetnessCollection != nullptr && pValue == nullptr )
            SW_LOG_ERROR_ONCE_ID( "Surface.WetnessParameterMissing", "Surface kinds: parameter '%#' is not in '%#' - footsteps treat the ground as dry", _wetnessParameter.c_str(),
                                  _wetnessCollection.c_str() );
        return pValue != nullptr ? MathUtil::clamp( pValue->_x, 0.0f, 1.0f ) : 0.0f;
    }

    shared_ptr<const SurfaceKindTable> SurfaceKindTable::findDefault()
    {
        const string&                      path   = engine::getSubsystem<EngineDefaultAssets>()._surfaceKinds.get();
        shared_ptr<const SurfaceKindTable> pTable = SharedAssetCache<SurfaceKindTable>::acquire( path ).snapshot();
        if ( pTable == nullptr )
            SW_LOG_ERROR_ID( "Surface.DefaultKindsCould", "Default surface kinds '%#' could not be loaded", path.c_str() );
        return pTable;
    }

    /** @brief 표면 종류 표 데이터 파일 종류입니다. */
    SW_SHARED_ASSET_CACHE( SurfaceKinds, SurfaceKindTable,
                           AssetTypeDef::makeDataFile( "surfacekinds", AssetPathRule{ {}, {}, ".surfacekinds.xml" }, AssetTypeLoader::of<SurfaceKindTable>( MemoryTag::Physics ) ) );
} // namespace sw
