#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

namespace sw
{
    SW_ASSET_TYPE( MaterialGraph, MaterialGraphDef::kAssetType );

    MaterialGraphNodeDef::MaterialGraphNodeDef() = default;

    const MaterialGraphValue* MaterialGraphNodeDef::findValue( string_view name ) const
    {
        return VectorUtil::findBy<&MaterialGraphValue::_name>( _listValue, name );
    }

    const MaterialGraphLink* MaterialGraphNodeDef::findLink( string_view pin ) const
    {
        return VectorUtil::findBy<&MaterialGraphLink::_pin>( _listLink, pin );
    }

    void MaterialGraphDef::validate( ValidationContext& context ) const
    {
        if ( _formatVersion != kAssetType._formatVersion )
            context.addError( "MaterialGraph.WrongVersion", "formatVersion %# is not the current %#", _formatVersion, kAssetType._formatVersion );
    }

    string MaterialGraphDef::saveToString() const
    {
        return XMLSerializer::serialize( this, *StaticType(), SerializeWriteParams().withoutDefaults() );
    }

    bool MaterialGraphDef::saveToFile( const AbsolutePath& absPath, const AssetID& baseID ) const
    {
        if ( baseID.isEmpty() )
            return ReflectedXMLFile::saveDesc( absPath, *this );
        return ReflectedXMLFile::saveDescAsChild( absPath, *this, baseID );
    }

    optional<uint32> MaterialGraphDef::findNodeIndex( string_view name ) const
    {
        return VectorUtil::findIndexBy<&MaterialGraphNodeDef::_name, uint32>( _listNode, name );
    }
} // namespace sw
