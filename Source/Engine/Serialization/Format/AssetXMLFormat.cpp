#include "pch.h"

#include "Engine/Serialization/Format/AssetXMLFormat.h"

#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Serialization/XML/XMLDocument.h"

namespace sw
{
    namespace
    {
        struct AssetXMLFormatInternal
        {
            static constexpr int32 kVersionBase = 10; ///< 판 글은 10 진수다
        };
    } // namespace

    optional<AssetFormatVersion> AssetXMLFormat::readXMLVersion( XMLNode root )
    {
        const utf8* pAttr = root.isValid() ? root.findAttribute( kXMLAttributeName ) : nullptr;
        if ( StringUtil::isNullOrEmpty( pAttr ) )
            return nullopt;
        // 읽지 못했거나 버전 타입에 담기지 않으면 가장 큰 버전으로 본다 — "지원하는 것보다 새 형식" 으로 거절된다. 잘라 담으면
        // "4294967296" · "-1" 이 0(첫 버전)으로 읽혀 그 거절을 지나친다.
        uint64 ver{ 0 };
        if ( StringUtil::parseUint64( pAttr, ver, AssetXMLFormatInternal::kVersionBase ) == false || ver > static_cast<uint64>( std::numeric_limits<AssetFormatVersion>::max() ) )
            return std::numeric_limits<AssetFormatVersion>::max();
        return static_cast<AssetFormatVersion>( ver );
    }

    void AssetXMLFormat::writeXMLVersion( XMLNode root, AssetFormatVersion version )
    {
        if ( root.isValid() == false )
            return;

        const string versionString = sw::to_string( static_cast<uint32>( version ) );

        if ( root.findAttribute( kXMLAttributeName ) != nullptr )
        {
            root.setAttribute( kXMLAttributeName, versionString.c_str() );
            return;
        }
        root.appendAttribute( kXMLAttributeName, versionString.c_str() );
    }

    bool AssetXMLFormat::upgradeToCurrentXMLVersion( const AssetTypeDef& type, XMLNode root )
    {
        if ( root.isValid() == false )
            return false;
        const optional<AssetFormatVersion> version = readXMLVersion( root );
        if ( version.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetFormat.AssetFormatVersionMissing", "%# asset has no '%#' - write the current version (%#) on the root", type._name, kXMLAttributeName, type._formatVersion );
            return false;
        }
        if ( *version == type._formatVersion )
            return true;
        FormatUpgradePayload payload = FormatUpgradePayload::forAssetXML( root );
        if ( FormatUpgradeStep::upgrade( type._name, *version, type._formatVersion, payload ) == false )
        {
            SW_LOG_ERROR_ID( "AssetFormat.AssetFormatVersionDoesNot", "%# asset formatVersion %# could not be raised to the supported %# - add the missing upgrade step or rewrite the data", type._name, *version,
                             type._formatVersion );
            return false;
        }
        writeXMLVersion( root, type._formatVersion ); // 올린 글은 현재 판이다 — 다시 저장하면 새 판으로 남는다
        return true;
    }
} // namespace sw
