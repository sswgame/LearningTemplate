#include "pch.h"

#include "Engine/World/Character/Fit/FitTables.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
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

    bool FitTables::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "FitTables", *this, &FitTables::readRoot );
    }

    bool FitTables::loadFromAsset( const AssetID& assetID )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "FitTables", *this, &FitTables::readRoot );
    }

    void FitTables::readRoot( const XMLNode& root, CharacterDataReader& reader )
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
            const IFitOperator* pOperator = interaction._operator.empty() ? nullptr : IFitOperator::find( interaction._operator );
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
        static_assert( AppearanceGeometry::kNoGroup == MathUtil::kMaxUInt16, "아래의 최소 비교는 kNoGroup 이 어느 영역 번호보다 크다는 데 기댄다" );
        const uint32 vertexCount = geometry.getVertexCount();
        outListVertexRegion.assign( vertexCount, AppearanceGeometry::kNoGroup );
        // 정점을 한 번만 훑으려고 영역 표를 뒤집는다: 본 → 그 본을 적은 영역들(같은 본이 두 번 적혔으면 두 번 든다), 칠한 그룹 → 그 그룹을 적은 첫 영역.
        const bool             bGrouped = geometry._listVertexGroup.size() == vertexCount;
        const bool             bSkinned = geometry.isSkinned();
        vector<vector<uint16>> listBoneRegion( bones.getBoneCount() );
        vector<uint16>         listGroupRegion( geometry._listGroupName.size(), AppearanceGeometry::kNoGroup );
        for ( size_t regionIndex = 0; regionIndex < _listRegion.size(); ++regionIndex )
        {
            const BodyRegionDef& region = _listRegion[regionIndex];
            if ( region._group.empty() == false )
            {
                const optional<uint16> group = geometry.findGroup( region._group );
                if ( group.has_value() && listGroupRegion[*group] == AppearanceGeometry::kNoGroup )
                    listGroupRegion[*group] = static_cast<uint16>( regionIndex );
                continue;
            }
            for ( const hashed_string& boneName : region._listBone )
            {
                const optional<uint32> boneIndex = bones.findBone( boneName );
                if ( boneIndex.has_value() )
                    listBoneRegion[*boneIndex].push_back( static_cast<uint16>( regionIndex ) );
            }
        }
        // 정점끼리 독립이라 구간으로 나눠 돌린다(정점이 가장 많은 몸이 부품 나누기만으로는 한 스레드에 남는다). 본문은 형상 · 뒤집은 표를 읽기만 하고, 제 구간의 칸과 구간마다 만든 합 칸에만 쓴다.
        EngineThreadAccess::parallelFor(
            vertexCount, ParallelSchedule::byCost(),
            [this, &geometry, &listBoneRegion = std::as_const( listBoneRegion ), &listGroupRegion = std::as_const( listGroupRegion ), bGrouped, bSkinned]( uint32 start, uint32 end, span<uint16> outListRegion )
        {
            vector<float32> listRegionWeight( _listRegion.size(), 0.0f ); ///< 이 정점의 영역마다 가중치 합. 정점이 닿은 칸만 쓰고 되돌린다
            for ( uint32 vertex = start; vertex < end; ++vertex )
            {
                uint16& outRegion = outListRegion[vertex - start];
                if ( bGrouped && geometry._listVertexGroup[vertex] < listGroupRegion.size() )
                    outRegion = listGroupRegion[geometry._listVertexGroup[vertex]];
                if ( bSkinned == false )
                    continue;
                const MeshSkinVertex& influence = geometry._listSkin[vertex];
                for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                {
                    if ( influence._arrJoint[slot] >= listBoneRegion.size() )
                        continue;
                    for ( const uint16 regionIndex : listBoneRegion[influence._arrJoint[slot]] )
                    {
                        listRegionWeight[regionIndex] += influence._arrWeight[slot];
                    }
                }
                for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                {
                    if ( influence._arrJoint[slot] >= listBoneRegion.size() )
                        continue;
                    for ( const uint16 regionIndex : listBoneRegion[influence._arrJoint[slot]] )
                    {
                        const float32 weight          = listRegionWeight[regionIndex]; // 같은 영역을 다시 만나면 0 이라 판정에 걸리지 않는다
                        listRegionWeight[regionIndex] = 0.0f;
                        if ( weight >= _listRegion[regionIndex]._minWeight && weight > 0.0f )
                            outRegion = MathUtil::min( outRegion, regionIndex );
                    }
                }
            }
        },
            span<uint16>( outListVertexRegion ) );
    }
} // namespace sw

#include "FitTables.cpp.gen.inl"
