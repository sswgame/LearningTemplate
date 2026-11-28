#include "pch.h"

#include "Engine/Character/Fit/FitPartDef.h"

#include "Core/Foundation/StagedRead.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Character/Fit/AppearanceGeometry.h"
#include "Engine/Character/Fit/FitTables.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct FitPartDefInternal
        {
            /** @brief "names unknown <종류> '<이름>'" 문제를 더합니다(피팅 표에 없는 이름). */
            static void addNameIssue( ValidationContext& outIssues, const utf8* pKind, const hashed_string& name )
            {
                utf8 arrMessage[constant::buffer::kMax256]{};
                formatstring( arrMessage, constant::buffer::kMax256, "names unknown %# '%#'", pKind, name.c_str() );
                outIssues.addError( "FitPart.NameUnknown", "%#", arrMessage );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool FitPartDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        CharacterDataReader reader( sourceName );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.parseRoot( document, xmlText, "PartFit", root );
        return StagedRead::into( *this, [&]( FitPartDef& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            return reader.finish();
        } );
    }

    bool FitPartDef::loadFromAsset( const AssetID& assetID )
    {
        CharacterDataReader reader( assetID.view() );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.loadRoot( document, assetID, "PartFit", root );
        return StagedRead::into( *this, [&]( FitPartDef& staged )
        {
            if ( bRoot )
                staged.readRoot( root, reader );
            return reader.finish();
        } );
    }

    void FitPartDef::readRoot( const XMLNode& root, CharacterDataReader& reader )
    {
        // 새 값에만 부른다(StagedRead::into) — 칸을 비우지 않고 더한다.
        FitPartRootParams rootParams;
        (void)reader.readProperties( root, rootParams ); // 오류는 읽개의 목록에 쌓인다
        _layer   = rootParams._layer;
        _profile = rootParams._profile;
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            const utf8* pName = child.getName();
            if ( StringUtil::equals( pName, "Hide" ) )
            {
                FitHideParams hide;
                (void)reader.readProperties( child, hide );
                const hashed_string& region = hide._region;
                if ( region.empty() == false )
                    _listHiddenRegion.push_back( region );
            }
            else if ( StringUtil::equals( pName, "Ring" ) )
            {
                FitRingDef ring;
                const bool bPropertiesRead = reader.readProperties( child, ring ); // 반지름 > 0 · 폭 >= 0 은 PROPERTY 가 본다
                if ( bPropertiesRead && ring._axis.getLengthSquared() <= 0.0f )
                    reader.addError( "Character.FitRingInvalid", child, "needs a non-zero axis" );
                else
                    _listRing.push_back( ring );
            }
            else if ( StringUtil::equals( pName, "Corrective" ) )
            {
                FitCorrectiveDef corrective;
                (void)reader.readProperties( child, corrective );
                for ( XMLNode deltaNode = child.findChild(); deltaNode; deltaNode = deltaNode.findNextSibling() )
                {
                    if ( StringUtil::equals( deltaNode.getName(), "Delta" ) == false )
                    {
                        reader.reportUnknownElement( deltaNode );
                        continue;
                    }
                    FitCorrectiveDelta delta;
                    if ( reader.readProperties( deltaNode, delta ) ) // 정점 번호는 부호 없는 수라 음수는 읽기 오류다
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
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "ring names unknown bone '%#'", ring._bone.c_str() );
                outIssues.addError( "FitPart.RingBoneUnknown", "%#", builder.view() );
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
                    StringBuilder<constant::buffer::kMax64> message;
                    message.appendFormat( "corrective delta names vertex %# beyond the mesh", delta._vertex );
                    outIssues.addError( "FitPart.CorrectiveVertexOutOfRange", "%#", message.view() );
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
