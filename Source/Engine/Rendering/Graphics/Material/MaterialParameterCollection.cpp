#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/Diagnostics/Observability/IStateChangeListener.h"
#include "Engine/Rendering/Graphics/Material/MaterialPacking.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct MaterialParameterCollectionInternal
        {
            /** @brief 종류의 로더입니다(카탈로그 편집기 · 맵 검사의 검증). 실행 중 묶음은 `MaterialParameterCollection::loadFromAsset` 이 같은 읽기로 만든다. */
            [[nodiscard]] static bool loadDef( const AssetID& assetID, MaterialParameterCollectionDef& outDef ) { return ReflectedXMLFile::loadAsset( assetID, outDef ); }

            static bool isSameValue( const float4& left, const float4& right ) { return left._x == right._x && left._y == right._y && left._z == right._z && left._w == right._w; }
        };
    } // namespace

    void MaterialParameterCollectionDef::validate( ValidationContext& context ) const
    {
        for ( size_t index = 0; index < _listParameter.size(); ++index )
        {
            bool bBadName = _listParameter[index]._name.empty();
            for ( size_t otherIndex = 0; otherIndex < index; ++otherIndex )
            {
                bBadName = bBadName || _listParameter[otherIndex]._name == _listParameter[index]._name;
                if ( _listParameter[index]._global != MaterialGlobalSlot::None && _listParameter[otherIndex]._global == _listParameter[index]._global )
                    context.addError( "MaterialParameterCollection.GlobalRepeated", "'%#' and '%#' feed the same shader global", _listParameter[otherIndex]._name, _listParameter[index]._name );
            }
            if ( bBadName )
                context.addError( "MaterialParameterCollection.BadName", "parameter %# has an empty or repeated name '%#'", index, _listParameter[index]._name );
        }
    }

    shared_ptr<MaterialParameterCollection> MaterialParameterCollection::load( const AssetID& assetID )
    {
        return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<MaterialParameterCollectionCachePolicy>>().load( assetID );
    }

    MaterialParameterCollection::MaterialParameterCollection( const MaterialParameterCollectionDef& desc )
        : _listEntry{}
        , _assetName{}
        , _generation{ 1u }
    {
        assignEntries( desc );
    }

    void MaterialParameterCollection::assignEntries( const MaterialParameterCollectionDef& desc )
    {
        _listEntry.clear();
        _listEntry.reserve( desc._listParameter.size() );
        for ( const MaterialParameterCollectionEntryDef& parameter : desc._listParameter )
        {
            _listEntry.push_back( Entry{ hashed_string( string_view( parameter._name ) ), parameter._value, parameter._value, parameter._global } );
        }
    }

    shared_ptr<MaterialParameterCollection> MaterialParameterCollection::loadFromAsset( const AssetID& assetID )
    {
        MaterialParameterCollectionDef desc;
        if ( ReflectedXMLFile::loadAsset( assetID, desc ) == false )
            return nullptr;
        shared_ptr<MaterialParameterCollection> collection = sw::make_shared<MaterialParameterCollection>( std::move( desc ) );
        collection->_assetName                             = string( assetID.view() );
        return collection;
    }

    bool MaterialParameterCollection::reloadFromAsset( const AssetID& assetID )
    {
        MaterialParameterCollectionDef desc;
        if ( ReflectedXMLFile::loadAsset( assetID, desc ) == false )
            return false;
        replaceValues( desc );
        SW_LOG_INFO_ID( "MaterialParameterCollection.Reloaded", "Material parameter collection '%#' reloaded (generation %#)", assetID.view(), getGeneration() );
        return true;
    }

    void MaterialParameterCollection::replaceValues( const MaterialParameterCollectionDef& desc )
    {
        assignEntries( desc );
        _generation.bump( nullptr ); // 묶음 값은 그것을 읽는 머티리얼 모두에 닿는다 — 주인을 모르는 변경이라 읽는 쪽이 전부 다시 본다
    }

    uint32 MaterialParameterCollection::restoreFileValues()
    {
        uint32 restoredCount{ 0 };
        bool   bMaterialValueRestored{ false };
        for ( Entry& entry : _listEntry )
        {
            if ( MaterialParameterCollectionInternal::isSameValue( entry._value, entry._fileValue ) )
                continue;
            entry._value = entry._fileValue;
            ++restoredCount;
            bMaterialValueRestored = bMaterialValueRestored || entry._global == MaterialGlobalSlot::None; // 전역 값은 프레임 상수로 간다(`setValue` 와 같다)
        }
        if ( bMaterialValueRestored )
            _generation.bump( nullptr );
        return restoredCount;
    }

    const float4* MaterialParameterCollection::findValue( const hashed_string& name ) const
    {
        const Entry* pEntry = VectorUtil::findBy<&Entry::_name>( _listEntry, name );
        return pEntry != nullptr ? &pEntry->_value : nullptr;
    }

    bool MaterialParameterCollection::setValue( const hashed_string& name, const float4& value )
    {
        Entry* pEntry = VectorUtil::findBy<&Entry::_name>( _listEntry, name );
        if ( pEntry == nullptr )
        {
            SW_LOG_ERROR_ID( "MaterialParameterCollection.UnknownParameter", "Material parameter collection '%#' has no parameter '%#'", _assetName, name.c_str() );
            return false;
        }
        if ( MaterialParameterCollectionInternal::isSameValue( pEntry->_value, value ) == false )
        {
            const ScopedStateChange change( StateChangeType::Parameter, this, _assetName, name, [pEntry]
            { return MaterialPacking::formatFloats( pEntry->_value.data(), 4 ); } );
            pEntry->_value = value;
            if ( pEntry->_global != MaterialGlobalSlot::None )
                return true;             // 전역 값은 프레임 상수로 간다 — 다시 볼 머티리얼이 없다
            _generation.bump( nullptr ); // 묶음 값은 그것을 읽는 머티리얼 모두에 닿는다 — 주인을 모르는 변경이라 읽는 쪽이 전부 다시 본다
        }
        return true;
    }

    bool MaterialParameterCollection::isGlobal( const hashed_string& name ) const
    {
        const Entry* pEntry = VectorUtil::findBy<&Entry::_name>( _listEntry, name );
        return pEntry != nullptr && pEntry->_global != MaterialGlobalSlot::None;
    }

    bool MaterialParameterCollection::writeGlobals( MaterialGlobals& inoutGlobals ) const
    {
        uint32 fedMask{ 0 };
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._global == MaterialGlobalSlot::None )
                continue;
            const MaterialGlobal global    = MaterialGlobals::getGlobal( entry._global );
            inoutGlobals._arrValue[global] = entry._value;
            fedMask |= 1u << static_cast<uint32>( global );
        }
        return fedMask == MaterialGlobals::kCollectionGlobalMask;
    }

    SW_BUILT_IN_ASSET_CACHE( MaterialParameterCollection, AssetCache<MaterialParameterCollectionCachePolicy> );
    SW_ASSET_TYPE( MaterialParameterCollection, MaterialParameterCollectionDef::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::with<MaterialParameterCollectionDef, &MaterialParameterCollectionInternal::loadDef>( MaterialParameterCollectionCachePolicy::kMemoryTag ) ) );
} // namespace sw
