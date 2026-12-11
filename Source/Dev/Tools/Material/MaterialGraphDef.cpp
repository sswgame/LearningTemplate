#include "pch.h"

#include "Dev/Tools/Material/MaterialGraphDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    SW_ASSET_TYPE( MaterialGraph, MaterialGraphDef::kAssetType );

    MaterialGraphNodeDef::MaterialGraphNodeDef() = default;

    const MaterialGraphValue* MaterialGraphNodeDef::findValue( string_view name ) const
    {
        for ( const MaterialGraphValue& value : _listValue )
        {
            if ( value._name == name )
                return &value;
        }
        return nullptr;
    }

    const MaterialGraphLink* MaterialGraphNodeDef::findLink( string_view pin ) const
    {
        for ( const MaterialGraphLink& link : _listLink )
        {
            if ( link._pin == pin )
                return &link;
        }
        return nullptr;
    }

    void MaterialGraphDef::validate( ValidationContext& context ) const
    {
        if ( _formatVersion != kAssetType._formatVersion )
            context.addError( "MaterialGraph.WrongVersion", "formatVersion %# is not the current %#", _formatVersion, kAssetType._formatVersion );
    }

    string MaterialGraphDef::saveToString() const
    {
        return XMLSerializer::serialize( this, *StaticType() );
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
