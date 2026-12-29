#include "pch.h"

#include "Engine/World/Character/Fit/FitPartDef.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/FitTables.h"

namespace sw
{
    /** @brief 피팅 부품 파일 루트(`<PartFit layer profile>`)의 칸입니다. */
    REFLECT()
    struct FitPartRootParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _layer{};
        PROPERTY( Required )
        hashed_string _profile{};
    };

    /** @brief `<Hide region>` 의 칸입니다. */
    REFLECT()
    struct FitHideParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _region{};
    };

    namespace
    {
        struct FitPartDefInternal
        {
            /** @brief "names unknown <종류> '<이름>'" 문제를 더합니다(피팅 표에 없는 이름). */
            static void addNameIssue( ValidationContext& outIssues, const utf8* pType, const hashed_string& name )
            {
                outIssues.addError( "FitPart.NameUnknown", "names unknown %# '%#'", pType, name.c_str() );
            }
        };
    } // namespace

    bool FitPartDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( xmlText, sourceName ), "PartFit", *this, &FitPartDef::readRoot );
    }

    bool FitPartDef::loadFromAsset( const AssetID& assetID )
    {
        return CharacterDataReader::loadStaged( CharacterDataSource::loadFromAsset( assetID ), "PartFit", *this, &FitPartDef::readRoot );
    }

    void FitPartDef::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        // 새 값에만 부른다(`CharacterDataReader::loadStaged`). 칸을 비우지 않고 더한다.
        FitPartRootParams rootParams = reader.readProperties<FitPartRootParams>( root )._value; // 오류는 읽개의 목록에 쌓인다
        _layer                       = rootParams._layer;
        _profile                     = rootParams._profile;
        for ( const XMLNode child : root.children() )
        {
            const utf8* pName = child.getName();
            if ( XMLNode::isSameName( pName, "Hide" ) )
            {
                FitHideParams        hide   = reader.readProperties<FitHideParams>( child )._value;
                const hashed_string& region = hide._region;
                if ( region.empty() == false )
                    _listHiddenRegion.push_back( region );
            }
            else if ( XMLNode::isSameName( pName, "Ring" ) )
            {
                auto [ring, bPropertiesRead] = reader.readProperties<FitRingDef>( child ); // 반지름 > 0 · 폭 >= 0 은 PROPERTY 가 본다
                if ( bPropertiesRead && ring._axis.getLengthSquared() <= 0.0f )
                    reader.addError( "Character.FitRingInvalid", child, "needs a non-zero axis" );
                else
                    _listRing.push_back( ring );
            }
            else if ( XMLNode::isSameName( pName, "Corrective" ) )
            {
                FitCorrectiveDef corrective = reader.readProperties<FitCorrectiveDef>( child )._value;
                for ( const XMLNode deltaNode : child.children() )
                {
                    if ( deltaNode.isNamed( "Delta" ) == false )
                    {
                        reader.reportUnknownElement( deltaNode );
                        continue;
                    }
                    auto [delta, bDeltaRead] = reader.readProperties<FitCorrectiveDelta>( deltaNode );
                    if ( bDeltaRead ) // 정점 번호는 부호 없는 수라 음수는 읽기 오류다
                        corrective._listDelta.push_back( delta );
                }
                _listCorrective.push_back( std::move( corrective ) );
            }
            else
            {
                reader.reportUnknownElement( child );
            }
        }
    }

    bool FitPartDef::validateNames( const FitTables& tables, ValidationContext& outIssues ) const
    {
        bool bValid = true;
        if ( _layer.empty() == false && tables.findLayer( _layer ) == nullptr )
        {
            bValid = false;
            FitPartDefInternal::addNameIssue( outIssues, "layer", _layer );
        }
        if ( _profile.empty() == false && tables.findProfile( _profile ) == nullptr )
        {
            bValid = false;
            FitPartDefInternal::addNameIssue( outIssues, "profile", _profile );
        }
        for ( const hashed_string& region : _listHiddenRegion )
        {
            if ( tables.findRegionIndex( region ).has_value() )
                continue;
            bValid = false;
            FitPartDefInternal::addNameIssue( outIssues, "region", region );
        }
        return bValid;
    }

    bool FitPartDef::validate( const CharacterBoneArray* pBones, const AppearanceGeometry* pGeometry, ValidationContext& outIssues ) const
    {
        bool bValid = true;
        if ( pBones != nullptr )
        {
            for ( const FitRingDef& ring : _listRing )
            {
                if ( ring._bone.empty() || pBones->findBone( ring._bone ).has_value() )
                    continue;
                bValid = false;
                outIssues.addError( "FitPart.RingBoneUnknown", "ring names unknown bone '%#'", ring._bone.c_str() );
            }
        }
        if ( pGeometry != nullptr )
        {
            for ( const FitCorrectiveDef& corrective : _listCorrective )
            {
                for ( const FitCorrectiveDelta& delta : corrective._listDelta )
                {
                    if ( delta._vertex < pGeometry->getVertexCount() )
                        continue;
                    bValid = false;
                    outIssues.addError( "FitPart.CorrectiveVertexOutOfRange", "corrective delta names vertex %# beyond the mesh", delta._vertex );
                }
            }
        }
        return bValid;
    }

    void FitPartDef::setLayerAndProfile( const hashed_string& layer, const hashed_string& profile )
    {
        _layer   = layer;
        _profile = profile;
    }
} // namespace sw

#include "FitPartDef.cpp.gen.inl"
