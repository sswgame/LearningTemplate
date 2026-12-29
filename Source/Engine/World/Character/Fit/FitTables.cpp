#include "pch.h"

#include "Engine/World/Character/Fit/FitTables.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/IFitOperator.h"

namespace sw
{
    /** @brief 피팅 테이블 파일 루트(`<FitTables>`)입니다. 종류마다 되풀이하는 자식 원소이고 종류 안의 차례가 테이블 순서다. */
    REFLECT()
    struct FitTablesRootParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Layer" )
        vector<FitLayerDef> _listLayer{};
        PROPERTY( XMLForm = Repeated, Name = "Region" )
        vector<BodyRegionDef> _listRegion{};
        PROPERTY( XMLForm = Repeated, Name = "Profile" )
        vector<FitProfileDef> _listProfile{};
        PROPERTY( XMLForm = Repeated, Name = "Interaction" )
        vector<FitInteractionDef> _listInteraction{};
    };

    optional<float32> FitInteractionDef::findArgument( const hashed_string& name ) const
    {
        const FitArgument* pArgument = VectorUtil::findBy<&FitArgument::_name>( _listArgument, name );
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
        for ( FitLayerDef& layer : params._listLayer )
        {
            if ( layer._name.empty() )
                continue;
            if ( findLayer( layer._name ) != nullptr )
                reader.addError( "Character.FitLayerRepeated", "<Layer> repeats layer '%#'", layer._name.c_str() );
            else
                _listLayer.push_back( layer );
        }
        for ( BodyRegionDef& region : params._listRegion )
        {
            if ( region._listBone.empty() == region._group.empty() )
                reader.addError( "Character.FitRegionSourceInvalid", "<Region name=\"%#\"> needs exactly one of 'bones' (bone weights) or 'group' (painted vertex group)", region._name.c_str() );
            if ( region._name.empty() )
                continue;
            if ( findRegionIndex( region._name ).has_value() )
                reader.addError( "Character.FitRegionRepeated", "<Region> repeats region '%#'", region._name.c_str() );
            else
                _listRegion.push_back( std::move( region ) );
        }
        for ( FitProfileDef& profile : params._listProfile )
        {
            if ( profile._name.empty() )
                continue;
            if ( findProfile( profile._name ) != nullptr )
                reader.addError( "Character.FitProfileRepeated", "<Profile> repeats profile '%#'", profile._name.c_str() );
            else
                _listProfile.push_back( profile );
        }
        // 프로필이 뒤에 적혀도 되게, 상호작용은 프로필을 다 모은 뒤에 대조한다.
        for ( FitInteractionDef& interaction : params._listInteraction )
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
                for ( const FitArgument& argument : interaction._listArgument )
                {
                    if ( pOperator->canAcceptArgument( argument._name ) == false )
                        reader.addError( "Character.FitArgumentUnknown", "<Interaction> operator '%#' has no argument '%#'", interaction._operator.c_str(), argument._name.c_str() );
                }
            }
            _listInteraction.push_back( std::move( interaction ) );
        }
    }

    void FitTables::addLayer( const FitLayerDef& layer )
    {
        VectorUtil::upsertBy<&FitLayerDef::_name>( _listLayer, layer );
    }

    void FitTables::addRegion( const BodyRegionDef& region )
    {
        VectorUtil::upsertBy<&BodyRegionDef::_name>( _listRegion, region );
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
        // 영역의 본 목록을 본 번호마다 나온 횟수 표로 편다. 정점 슬롯마다 본 목록을 훑지 않고 표 한 칸을 읽는다(같은 본이 두 번 적혔으면 두 번 더해 덧셈 순서까지 같다).
        vector<uint8> listBoneUseCount;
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
            listBoneUseCount.assign( bones.getBoneCount(), 0 );
            for ( const hashed_string& boneName : region._listBone )
            {
                const optional<uint32> boneIndex = bones.findBone( boneName );
                if ( boneIndex.has_value() )
                    ++listBoneUseCount[*boneIndex];
            }
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                if ( outListVertexRegion[vertex] != CharacterGeometryConstant::kNoGroup )
                    continue;
                const SkinInfluence& influence = geometry._listSkin[vertex];
                float32              weight    = 0.0f;
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    const uint32 joint    = static_cast<uint32>( influence._arrJoint[slot] );
                    const uint32 useCount = joint < listBoneUseCount.size() ? listBoneUseCount[joint] : 0u;
                    for ( uint32 use = 0; use < useCount; ++use )
                    {
                        weight += influence._arrWeight[slot];
                    }
                }
                if ( weight >= region._minWeight && weight > 0.0f )
                    outListVertexRegion[vertex] = static_cast<uint16>( regionIndex );
            }
        }
    }
} // namespace sw

#include "FitTables.cpp.gen.inl"
