#include "pch.h"

#include "Engine/World/Character/Fit/FitTables.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/IFitOperator.h"

namespace sw
{
    optional<float32> FitInteractionDef::findArgument( const hashed_string& name ) const
    {
        const FitArgument* pArgument = VectorUtil::findBy<&FitArgument::_name>( _arguments, name );
        if ( pArgument == nullptr )
            return nullopt;
        return pArgument->_value;
    }

    bool FitTables::loadFromDetachedText( string_view xmlText, string_view sourceName, const FitOperatorRegistry& operators )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "FitTables", *this, &FitTables::readRoot, operators );
    }

    bool FitTables::loadFromAsset( const AssetID& assetID, const FitOperatorRegistry& operators )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "FitTables", *this, &FitTables::readRoot, operators );
    }

    void FitTables::readRoot( const XMLNode& root, const FitOperatorRegistry& operators, CharacterDataReader& reader )
    {
        // 칸 · 필수 · 범위 · 모르는 이름은 스키마가 본다. 여기서는 줄 사이의 관계(겹친 이름 · 모르는 프로필 · 연산 · 인자)만 본다.
        FitTablesRootParams params = reader.readProperties<FitTablesRootParams>( root )._value;
        for ( FitLayerDef& layer : params._layers )
        {
            if ( layer._name.empty() )
                continue;
            if ( findLayer( layer._name ) != nullptr )
                reader.addError( "Character.FitLayerRepeated", "<Layer> repeats layer '%#'", layer._name.c_str() );
            else
                _layers.push_back( layer );
        }
        for ( BodyRegionDef& region : params._regions )
        {
            if ( region._boneList.empty() == region._group.empty() )
                reader.addError( "Character.FitRegionSourceInvalid", "<Region name=\"%#\"> needs exactly one of 'bones' (bone weights) or 'group' (painted vertex group)", region._name.c_str() );
            if ( region._name.empty() )
                continue;
            if ( findRegionIndex( region._name ).has_value() )
                reader.addError( "Character.FitRegionRepeated", "<Region> repeats region '%#'", region._name.c_str() );
            else
                _regions.push_back( std::move( region ) );
        }
        for ( FitProfileDef& profile : params._profiles )
        {
            if ( profile._name.empty() )
                continue;
            if ( findProfile( profile._name ) != nullptr )
                reader.addError( "Character.FitProfileRepeated", "<Profile> repeats profile '%#'", profile._name.c_str() );
            else
                _profiles.push_back( profile );
        }
        // 프로필이 뒤에 적혀도 되게, 상호작용은 프로필을 다 모은 뒤에 대조한다.
        for ( FitInteractionDef& interaction : params._interactions )
        {
            if ( interaction._inner.empty() == false && findProfile( interaction._inner ) == nullptr )
                reader.addError( "Character.FitProfileUnknown", "<Interaction> names unknown inner profile '%#'", interaction._inner.c_str() );
            if ( interaction._outer.empty() == false && findProfile( interaction._outer ) == nullptr )
                reader.addError( "Character.FitProfileUnknown", "<Interaction> names unknown outer profile '%#'", interaction._outer.c_str() );
            const IFitOperator* pOperator = interaction._operator.empty() ? nullptr : operators.findOperator( interaction._operator );
            if ( interaction._operator.empty() == false && pOperator == nullptr )
                reader.addError( "Character.FitOperatorUnknown", "<Interaction> names unknown operator '%#'", interaction._operator.c_str() );
            if ( pOperator != nullptr )
            {
                for ( const FitArgument& argument : interaction._arguments )
                {
                    if ( pOperator->canAcceptArgument( argument._name ) == false )
                        reader.addError( "Character.FitArgumentUnknown", "<Interaction> operator '%#' has no argument '%#'", interaction._operator.c_str(), argument._name.c_str() );
                }
            }
            _interactions.push_back( std::move( interaction ) );
        }
    }

    void FitTables::addLayer( const FitLayerDef& layer )
    {
        VectorUtil::upsertBy<&FitLayerDef::_name>( _layers, layer );
    }

    void FitTables::addRegion( const BodyRegionDef& region )
    {
        VectorUtil::upsertBy<&BodyRegionDef::_name>( _regions, region );
    }

    const FitLayerDef* FitTables::findLayer( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&FitLayerDef::_name>( _layers, name );
    }

    optional<uint32> FitTables::findRegionIndex( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&BodyRegionDef::_name, uint32>( _regions, name );
    }

    const FitProfileDef* FitTables::findProfile( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&FitProfileDef::_name>( _profiles, name );
    }

    void FitTables::collectInteractions( const hashed_string& innerProfile, const hashed_string& outerProfile, vector<const FitInteractionDef*>& outInteractions ) const
    {
        outInteractions.clear();
        for ( const FitInteractionDef& interaction : _interactions )
        {
            if ( interaction._inner == innerProfile && interaction._outer == outerProfile )
                outInteractions.push_back( &interaction );
        }
    }

    void FitTables::assignRegions( const AppearanceGeometry& geometry, const CharacterBoneArray& bones, vector<uint16>& outVertexRegions ) const
    {
        const uint32 vertexCount = geometry.getVertexCount();
        outVertexRegions.assign( vertexCount, CharacterGeometryConstant::kNoGroup );
        // 영역의 본 목록을 본 번호마다 나온 횟수 표로 편다. 정점 슬롯마다 본 목록을 훑지 않고 표 한 칸을 읽는다(같은 본이 두 번 적혔으면 두 번 더해 덧셈 순서까지 같다).
        vector<uint8> boneUseCounts;
        for ( size_t regionIndex = 0; regionIndex < _regions.size(); ++regionIndex )
        {
            const BodyRegionDef& region = _regions[regionIndex];
            if ( region._group.empty() == false )
            {
                const optional<uint16> group = geometry.findGroup( region._group );
                if ( group.has_value() == false || geometry._vertexGroups.size() != vertexCount )
                    continue;
                for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                {
                    if ( outVertexRegions[vertex] == CharacterGeometryConstant::kNoGroup && geometry._vertexGroups[vertex] == *group )
                        outVertexRegions[vertex] = static_cast<uint16>( regionIndex );
                }
                continue;
            }
            if ( geometry.isSkinned() == false )
                continue;
            boneUseCounts.assign( bones.getBoneCount(), 0 );
            for ( const hashed_string& boneName : region._boneList )
            {
                const optional<uint32> boneIndex = bones.findBone( boneName );
                if ( boneIndex.has_value() )
                    ++boneUseCounts[*boneIndex];
            }
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                if ( outVertexRegions[vertex] != CharacterGeometryConstant::kNoGroup )
                    continue;
                const SkinInfluence& influence = geometry._skins[vertex];
                float32              weight    = 0.0f;
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    const uint32 joint    = static_cast<uint32>( influence._jointArray[slot] );
                    const uint32 useCount = joint < boneUseCounts.size() ? boneUseCounts[joint] : 0u;
                    for ( uint32 use = 0; use < useCount; ++use )
                    {
                        weight += influence._weights[slot];
                    }
                }
                if ( weight >= region._minWeight && weight > 0.0f )
                    outVertexRegions[vertex] = static_cast<uint16>( regionIndex );
            }
        }
    }
} // namespace sw
