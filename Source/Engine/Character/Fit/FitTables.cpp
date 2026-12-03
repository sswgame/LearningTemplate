#include "pch.h"

#include "Engine/Character/Fit/FitTables.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StagedRead.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Fit/IFitOperator.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct FitTablesInternal
        {

            /** @brief `args="a=1 b=2"` 를 읽는다. 형식이 틀리면 오류. */
            static void readArguments( const XMLNode& node, CharacterDataReader& reader, vector<FitArgument>& outListArgument )
            {
                outListArgument.clear();
                for ( const string_view token : StringUtil::split( node.getAttributeText( "args" ), XMLReadUtil::kListSeparators, { ._bDropEmpty = true } ) )
                {
                    string_view name;
                    string_view valueText;
                    FitArgument argument;
                    if ( StringUtil::trySplitKeyValue( token, name, valueText ) == false || StringUtil::parseFloat( valueText, argument._value ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "has malformed argument '%#' (name=number)", token );
                        reader.addError( "Character.FitArgumentMalformed", node, message );
                        continue;
                    }
                    argument._name = hashed_string( name );
                    outListArgument.push_back( argument );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    optional<float32> FitInteractionDef::findArgument( const hashed_string& name ) const
    {
        for ( const FitArgument& argument : _listArgument )
        {
            if ( argument._name == name )
                return argument._value;
        }
        return nullopt;
    }
} // namespace sw

namespace sw
{
    bool FitTables::loadFromDetachedText( string_view xmlText, string_view sourceName, const FitOperatorRegistry& operators )
    {
        CharacterDataReader reader( sourceName );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.parseRoot( document, xmlText, "FitTables", root );
        return StagedRead::into( *this, [&]( FitTables& staged )
        {
            if ( bRoot )
                staged.readRoot( root, operators, reader );
            return reader.finish();
        } );
    }

    bool FitTables::loadFromAsset( const AssetID& assetID, const FitOperatorRegistry& operators )
    {
        CharacterDataReader reader( assetID.view() );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.loadRoot( document, assetID, "FitTables", root );
        return StagedRead::into( *this, [&]( FitTables& staged )
        {
            if ( bRoot )
                staged.readRoot( root, operators, reader );
            return reader.finish();
        } );
    }

    void FitTables::readRoot( const XMLNode& root, const FitOperatorRegistry& operators, CharacterDataReader& reader )
    {
        reader.reportUnexpectedAttributes( root );
        vector<XMLNode> listInteractionNode;
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            const utf8* pName = child.getName();
            if ( XMLNode::isSameName( pName, "Layer" ) )
            {
                FitLayerDef layer = reader.readProperties<FitLayerDef>( child )._value; // 칸은 FitLayerDef 의 PROPERTY — 오류는 읽개의 목록에 쌓인다
                if ( layer._name.empty() )
                    continue;
                if ( findLayer( layer._name ) != nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "repeats layer '%#'", layer._name.c_str() );
                    reader.addError( "Character.FitLayerRepeated", child, message );
                }
                else
                {
                    _listLayer.push_back( layer );
                }
            }
            else if ( XMLNode::isSameName( pName, "Region" ) )
            {
                BodyRegionDef region = reader.readProperties<BodyRegionDef>( child, { "bones" } )._value;
                reader.readAttribute( child, "bones", Requirement::Optional, region._listBone ); // 이름 목록 글이라 손으로 푼다
                const bool bHasBones = region._listBone.empty() == false;
                const bool bHasGroup = region._group.empty() == false;
                if ( bHasBones == bHasGroup )
                    reader.addError( "Character.FitRegionSourceInvalid", child, "needs exactly one of 'bones' (bone weights) or 'group' (painted vertex group)" );
                if ( region._name.empty() )
                    continue;
                if ( findRegionIndex( region._name ).has_value() )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "repeats region '%#'", region._name.c_str() );
                    reader.addError( "Character.FitRegionRepeated", child, message );
                }
                else
                {
                    _listRegion.push_back( std::move( region ) );
                }
            }
            else if ( XMLNode::isSameName( pName, "Profile" ) )
            {
                FitProfileDef profile = reader.readProperties<FitProfileDef>( child )._value; // 단단함 0..1 등 범위는 PROPERTY 가 본다
                if ( profile._name.empty() )
                    continue;
                if ( findProfile( profile._name ) != nullptr )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    formatstring( message.data(), message.capacity(), "repeats profile '%#'", profile._name.c_str() );
                    reader.addError( "Character.FitProfileRepeated", child, message );
                }
                else
                {
                    _listProfile.push_back( profile );
                }
            }
            else if ( XMLNode::isSameName( pName, "Interaction" ) )
            {
                // 프로필이 뒤에 적혀도 되게, 줄은 다 모은 뒤에 대조한다.
                listInteractionNode.push_back( child );
            }
            else
            {
                reader.reportUnknownElement( child );
            }
        }
        for ( const XMLNode& node : listInteractionNode )
        {
            FitInteractionDef interaction = reader.readProperties<FitInteractionDef>( node, { "args" } )._value; // 인자(`args`)는 `이름=수` 목록 글이라 손으로 푼다
            FitTablesInternal::readArguments( node, reader, interaction._listArgument );
            if ( interaction._inner.empty() == false && findProfile( interaction._inner ) == nullptr )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "names unknown inner profile '%#'", interaction._inner.c_str() );
                reader.addError( "Character.FitProfileUnknown", node, message );
            }
            if ( interaction._outer.empty() == false && findProfile( interaction._outer ) == nullptr )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "names unknown outer profile '%#'", interaction._outer.c_str() );
                reader.addError( "Character.FitProfileUnknown", node, message );
            }
            const IFitOperator* pOperator = interaction._operator.empty() ? nullptr : operators.findOperator( interaction._operator );
            if ( interaction._operator.empty() == false && pOperator == nullptr )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "names unknown operator '%#'", interaction._operator.c_str() );
                reader.addError( "Character.FitOperatorUnknown", node, message );
            }
            if ( pOperator != nullptr )
            {
                for ( const FitArgument& argument : interaction._listArgument )
                {
                    if ( pOperator->canAcceptArgument( argument._name ) == false )
                    {
                        fixed_string<constant::buffer::kMax256> message;
                        formatstring( message.data(), message.capacity(), "operator '%#' has no argument '%#'", interaction._operator.c_str(), argument._name.c_str() );
                        reader.addError( "Character.FitArgumentUnknown", node, message );
                    }
                }
            }
            _listInteraction.push_back( std::move( interaction ) );
        }
    }

    void FitTables::addLayer( const FitLayerDef& layer )
    {
        for ( FitLayerDef& existing : _listLayer )
        {
            if ( existing._name == layer._name )
            {
                existing = layer;
                return;
            }
        }
        _listLayer.push_back( layer );
    }

    void FitTables::addRegion( const BodyRegionDef& region )
    {
        for ( BodyRegionDef& existing : _listRegion )
        {
            if ( existing._name == region._name )
            {
                existing = region;
                return;
            }
        }
        _listRegion.push_back( region );
    }

    void FitTables::addInteraction( const FitInteractionDef& interaction )
    {
        _listInteraction.push_back( interaction );
    }

    const FitLayerDef* FitTables::findLayer( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&FitLayerDef::_name>( _listLayer, name );
    }

    optional<uint32> FitTables::findRegionIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&BodyRegionDef::_name, uint32>( _listRegion, name );
    }

    const FitProfileDef* FitTables::findProfile( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&FitProfileDef::_name>( _listProfile, name );
    }

    void FitTables::collectInteractions( const hashed_string& innerProfile, const hashed_string& outerProfile, vector<const FitInteractionDef*>& outListInteraction ) const
    {
        outListInteraction.clear();
        for ( const FitInteractionDef& interaction : _listInteraction )
        {
            if ( interaction._inner == innerProfile && interaction._outer == outerProfile )
                outListInteraction.push_back( &interaction );
        }
    }

    void FitTables::assignRegions( const AppearanceGeometry& geometry, const CharacterBoneArray& bones, vector<uint16>& outListVertexRegion ) const
    {
        const uint32 vertexCount = geometry.getVertexCount();
        outListVertexRegion.assign( vertexCount, CharacterGeometryConstant::kNoGroup );
        vector<uint32> listBoneIndex;
        for ( size_t regionIndex = 0; regionIndex < _listRegion.size(); ++regionIndex )
        {
            const BodyRegionDef& region = _listRegion[regionIndex];
            if ( region._group.empty() == false )
            {
                const optional<uint16> group = geometry.findGroup( region._group );
                if ( group.has_value() == false || geometry._listVertexGroup.size() != vertexCount )
                    continue;
                for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                {
                    if ( outListVertexRegion[vertex] == CharacterGeometryConstant::kNoGroup && geometry._listVertexGroup[vertex] == *group )
                        outListVertexRegion[vertex] = static_cast<uint16>( regionIndex );
                }
                continue;
            }
            if ( geometry.isSkinned() == false )
                continue;
            listBoneIndex.clear();
            for ( const hashed_string& boneName : region._listBone )
            {
                const optional<uint32> boneIndex = bones.findBone( boneName );
                if ( boneIndex.has_value() )
                    listBoneIndex.push_back( *boneIndex );
            }
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                if ( outListVertexRegion[vertex] != CharacterGeometryConstant::kNoGroup )
                    continue;
                const SkinInfluence& influence = geometry._listSkin[vertex];
                float32              weight    = 0.0f;
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    for ( const uint32 boneIndex : listBoneIndex )
                    {
                        if ( static_cast<uint32>( influence._arrJoint[slot] ) == boneIndex )
                            weight += influence._arrWeight[slot];
                    }
                }
                if ( weight >= region._minWeight && weight > 0.0f )
                    outListVertexRegion[vertex] = static_cast<uint16>( regionIndex );
            }
        }
    }
} // namespace sw
