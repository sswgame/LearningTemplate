#include "pch.h"

#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "sw/config/ScriptReadMembers/AssetMeta.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다

namespace sw
{
    optional<AssetSourceAddress> AssetSourceAddress::tryParse( string_view text )
    {
        AssetSourceAddress address;
        if ( StringUtil::startsWith( text, kStoreScheme ) )
        {
            const string_view rest = text.substr( kStoreScheme.size() );
            if ( rest.size() <= kContentHashLength || rest[kContentHashLength] != '/' )
                return nullopt;
            address._contentHash = rest.substr( 0, kContentHashLength );
            text                 = rest.substr( kContentHashLength + 1 );
            if ( CharUtil::isLowerHexText( address._contentHash ) == false )
                return nullopt;
        }
        const bool bDotName = text.empty() || text == "." || text == "..";
        if ( bDotName || text.find_first_of( "/\\:" ) != string_view::npos )
            return nullopt;
        address._name = text;
        return address;
    }

    string AssetSourceAddress::toText() const
    {
        if ( isStoredExternally() == false )
            return _name;
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#%#/%#", kStoreScheme, _contentHash, _name );
        return builder.toString();
    }

    string AssetMeta::toXML() const
    {
        // 저장소의 서술(.meta)과 `Scripts/assets/asset_guid.py` 의 make_meta_text 는 끝 줄바꿈이 없다 — 같은 바이트여야 저장 → 다시 읽기 → 저장이 같고
        // (editor.import_settings 되돌리기), 린트의 글 비교가 에디터가 쓴 서술을 바뀐 것으로 보지 않는다.
        string     text        = XMLSerializer::serialize( this, *StaticType(), SerializeWriteParams().withoutDefaults() );
        const auto isLineBreak = []( utf8 character )
        { return character == '\n' || character == '\r'; };
        while ( text.empty() == false && isLineBreak( text.back() ) )
        {
            text.pop_back();
        }
        return text;
    }

    optional<AssetGUID> AssetMeta::parseXML( string_view text, string_view sourceLabel )
    {
        // 설정 XML 과 같은 엄격한 읽기다 — 모르는 속성, 빠진 필수 칸, 읽지 못한 값이 모두 오류다.
        // 새 값에 읽어 GUID · 원본 자리까지 맞아야 옮긴다. 지면 이 서술은 그대로다.
        const string label{ sourceLabel };
        AssetMeta    staged;
        if ( XMLSerializer::deserialize( &staged, *StaticType(), text, SerializeReadParams().reportAs( label ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead() == false )
            return nullopt;
        optional<AssetGUID> guid = AssetGUID::tryParse( staged._guid );
        if ( guid.has_value() == false )
            SW_LOG_ERROR_ID( "AssetMeta.InvalidGUID", "%# has guid '%#' - a GUID is 32 lowercase hex digits", label, staged._guid );
        if ( AssetSourceAddress::tryParse( staged._source ).has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetMeta.InvalidSource", "%# has source '%#' - a source is a file name or store:<SHA-256>/<file name>", label, staged._source );
            return nullopt;
        }
        // 리맵 줄은 GUID 참조로만 가리키고 슬롯 하나에 한 줄이다 — 경로 글이나 겹친 슬롯은 어느 머티리얼을 쓸지 둘이 된다.
        for ( const AssetMaterialRemap& remap : staged._listMaterialRemap )
        {
            const bool bTwice = VectorUtil::findBy<&AssetMaterialRemap::_slot>( staged._listMaterialRemap, remap._slot ) != &remap; // 같은 슬롯의 앞 줄이 있다
            if ( bTwice || AssetIndex::parseReferenceText( remap._material ).has_value() == false )
            {
                SW_LOG_ERROR_ID( "AssetMeta.InvalidMaterialRemap", "%# remaps slot '%#' to '%#' - each slot appears once and points at a guid:<32 hex> reference", label, remap._slot, remap._material );
                return nullopt;
            }
        }
        if ( guid.has_value() )
            *this = std::move( staged );
        return guid;
    }

    optional<AssetGUID> AssetMeta::findGUID( string_view text )
    {
        constexpr string_view kGUIDKey = "_guid=\""; // `_guid` 칸의 XML 속성 머리(`toXML` 이 쓰는 꼴)
        const size_t          keyAt    = text.find( kGUIDKey );
        if ( keyAt == string_view::npos )
            return nullopt;
        const size_t valueAt  = keyAt + kGUIDKey.size();
        const size_t valueEnd = text.find( '"', valueAt );
        return valueEnd == string_view::npos ? nullopt : AssetGUID::tryParse( text.substr( valueAt, valueEnd - valueAt ) );
    }

    void AssetMeta::renameSource( string_view sourcePath )
    {
        optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( _source );
        SW_ASSERT( address.has_value() ); // 읽은 서술이면 늘 있다(`parseXML`)
        if ( address.has_value() == false )
            return;
        address->_name = PathUtil::getFileNamePart( sourcePath );
        _source        = address->toText();
    }

    string AssetMeta::makePath( string_view sourcePath )
    {
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", sourcePath, kExtension );
        return builder.toString();
    }

    bool AssetMeta::isSidecarPath( string_view path )
    {
        return StringUtil::endsWith( path, kExtension, TextCase::IgnoreCase );
    }

    string_view AssetMeta::getSourcePath( string_view sidecarPath )
    {
        SW_ASSERT( isSidecarPath( sidecarPath ) ); // 부르는 쪽이 서술 id 로 가른 뒤에 부른다
        return sidecarPath.substr( 0, sidecarPath.size() - kExtension.size() );
    }

    string AssetMeta::makeText( string_view sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride, const vector<AssetImportOutput>& listOutput,
                                const vector<AssetMaterialRemap>& listMaterialRemap )
    {
        AssetMeta meta;
        meta._guid               = guid.toString();
        meta._source             = PathUtil::getFileNamePart( sourcePath );
        meta._listImportOverride = listOverride;
        meta._listOutput         = listOutput;
        meta._listMaterialRemap  = listMaterialRemap;
        return meta.toXML();
    }

    optional<AssetGUID> AssetMeta::findOutputGUID( string_view outputName ) const
    {
        const AssetImportOutput* const pRow = findOutputRow( outputName );
        if ( pRow != nullptr )
            return AssetGUID::tryParse( pRow->_guid );
        const optional<AssetGUID> sourceGUID = AssetGUID::tryParse( _guid );
        if ( sourceGUID.has_value() == false )
            return nullopt;
        return AssetGUID::fromName( *sourceGUID, outputName );
    }

    const AssetImportOutput* AssetMeta::findOutputRow( string_view outputName ) const
    {
        return VectorUtil::findIf( _listOutput, [outputName]( const AssetImportOutput& output )
        { return StringUtil::equals( output._name, outputName, TextCase::IgnoreCase ); } );
    }

    bool AssetMeta::saveSidecar( const AbsolutePath& sourcePath, const AssetGUID& guid, const vector<AssetImportOverride>& listOverride, const vector<AssetMaterialRemap>& listMaterialRemap )
    {
        if ( FileUtil::writeFile( makePath( sourcePath ), makeText( sourcePath.str(), guid, listOverride, {}, listMaterialRemap ) ).has_value() )
            return true;
        SW_LOG_ERROR_ID( "AssetMeta.WriteFailed", "Could not write the asset identity beside '%#'", sourcePath.str() );
        return false;
    }
} // namespace sw
