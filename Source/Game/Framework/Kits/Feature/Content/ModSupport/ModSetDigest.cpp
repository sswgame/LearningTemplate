#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSetDigest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/NetSessionSubsystem.h"

namespace sw
{
    ModSetDigest ModSetDigest::make( vector<ModDigestEntry> listEntry )
    {
        ModSetDigest digest;
        digest._listEntry = std::move( listEntry );
        if ( digest._listEntry.empty() )
            return digest;
        Hasher hasher;
        for ( const ModDigestEntry& entry : digest._listEntry )
        {
            hasher.add( entry._id, TextCase::Exact )
                .add( entry._version._major )
                .add( entry._version._minor )
                .add( entry._version._patch )
                .add( entry._contentHash._arrByte, sizeof( entry._contentHash._arrByte ) );
        }
        const uint64 hash  = hasher.finish();
        digest._configHash = hash != 0 ? hash : 1; // 0 은 빈 구성의 값이다
        return digest;
    }

    uint32 ModSetDigest::foldWireVersion( uint32 wireVersion ) const
    {
        // 섞는 규칙은 넷 세션 한 곳이다 — 게임 인스턴스가 세션을 열 때 이 구성 해시(`IContentConfiguration`)를 같은 함수로 섞는다.
        NetSessionWireContent wireContent;
        wireContent._contentConfigHash = _listEntry.empty() ? uint64{ 0 } : _configHash;
        return NetSessionSubsystem::combineWireContent( wireVersion, wireContent );
    }

    string ModSetDigest::describeDifference( const ModSetDigest& other ) const
    {
        for ( const ModDigestEntry& theirs : other._listEntry )
        {
            const ModDigestEntry* pMine = findEntry( theirs._id );
            if ( pMine == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder3;
                resultBuilder3.appendFormat( "mod '%#' %# is missing here", theirs._id, theirs._version.toString() );
                return string( resultBuilder3.view() );
            }
            if ( pMine->_version != theirs._version )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder2;
                resultBuilder2.appendFormat( "mod '%#' is %# here but %# there", theirs._id, pMine->_version.toString(), theirs._version.toString() );
                return string( resultBuilder2.view() );
            }
            if ( pMine->_contentHash != theirs._contentHash )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "mod '%#' %# has different content here", theirs._id, theirs._version.toString() );
                return string( resultBuilder.view() );
            }
        }
        for ( const ModDigestEntry& mine : _listEntry )
        {
            if ( other.findEntry( mine._id ) == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "mod '%#' %# is only here", mine._id, mine._version.toString() );
                return string( resultBuilder.view() );
            }
        }
        if ( _configHash != other._configHash )
            return string( "the same mods are mounted in a different order" );
        return {};
    }

    bool ModSetDigest::validateSaveCompatible( const ModSetDigest& saved ) const
    {
        for ( const ModDigestEntry& savedEntry : saved._listEntry )
        {
            const ModDigestEntry* pActive = findEntry( savedEntry._id );
            if ( pActive == nullptr )
            {
                // 빠진 모드는 알리고 불러온다 — 콘텐츠 전용 모드라 그 에셋을 가리키던 것은 게임이 없는 것으로 다룬다(벨모라 확장 지역 → 일어설 자리).
                // 상용(Bethesda Creation · Paradox · 마인크래프트)도 경고 뒤 불러온다. 같은 id 의 다른 판은 내용이 달라 아래에서 거절한다.
                SW_LOG_WARNING_ID( "ModSetDigest.SaveModMissing", "The save was made with mod '%#' %#, which is not enabled - loading without it (its content is gone from this save)",
                                   savedEntry._id, savedEntry._version.toString() );
                continue;
            }
            if ( pActive->_version != savedEntry._version )
            {
                SW_LOG_ERROR_ID( "ModSetDigest.SaveModVersion", "The save was made with mod '%#' %#, but %# is enabled", savedEntry._id, savedEntry._version.toString(),
                                 pActive->_version.toString() );
                return false;
            }
        }
        return true;
    }

    string ModSetDigest::toText() const
    {
        StringBuilder<constant::buffer::kMax1024> text;
        for ( const ModDigestEntry& entry : _listEntry )
        {
            // 해시는 16 진수 64 자리(소문자)다.
            text.appendFormat( "%#%#@%##%#", text.size() == 0 ? "" : ";", entry._id, entry._version.toString(), HexUtil::encodeBytes( entry._contentHash._arrByte, sizeof( entry._contentHash._arrByte ) ) );
        }
        return string( text.view() );
    }

    bool ModSetDigest::parseText( string_view text, ModSetDigest& outDigest )
    {
        // 세이브 머리는 신뢰하지 않는 글이다 — 항목 수 · 중복도 허용 목록 읽기와 같은 기준으로 거절한다.
        const vector<string_view> listPart = StringUtil::split( text, ";", StringSplitParams{ false, true } );
        if ( listPart.size() > kMaxEntryCount )
        {
            SW_LOG_ERROR_ID( "ModSetDigest.TooManyEntries", "Mod set text lists %# mods, more than %#", listPart.size(), kMaxEntryCount );
            return false;
        }
        ModSetDigest parsed;
        for ( const string_view part : listPart )
        {
            const size_t   at   = part.find( '@' );
            const size_t   hash = part.find( '#' );
            ModDigestEntry entry;
            const bool     bShaped = at != string_view::npos && hash != string_view::npos && at < hash;
            if ( bShaped == false || readEntry( part.substr( 0, at ), part.substr( at + 1, hash - at - 1 ), part.substr( hash + 1 ), entry ) == false )
            {
                SW_LOG_ERROR_ID( "ModSetDigest.BadText", "Mod set entry '%#' is not id@major.minor.patch#hash", part );
                return false;
            }
            if ( parsed.findEntry( entry._id ) != nullptr )
            {
                SW_LOG_ERROR_ID( "ModSetDigest.DuplicateID", "Mod set text lists mod '%#' twice", entry._id );
                return false;
            }
            parsed._listEntry.push_back( std::move( entry ) );
        }
        outDigest = make( std::move( parsed._listEntry ) );
        return true;
    }

    bool ModSetDigest::readEntry( string_view idText, string_view versionText, string_view contentHashText, ModDigestEntry& outEntry )
    {
        ModDigestEntry entry;
        vector<uint8>  listHashByte;
        const bool     bRead = ModManifest::isValidID( idText ) && ModuleVersion::parse( versionText, entry._version ) && contentHashText.size() == kHashTextLength &&
                           HexUtil::decodeBytes( contentHashText, listHashByte ) && listHashByte.size() == sizeof( entry._contentHash._arrByte );
        if ( bRead == false )
            return false;
        Memory::copy( entry._contentHash._arrByte, listHashByte.data(), listHashByte.size() );
        entry._id = string{ idText };
        outEntry  = std::move( entry );
        return true;
    }

    const ModDigestEntry* ModSetDigest::findEntry( string_view id ) const
    {
        return VectorUtil::findBy<&ModDigestEntry::_id>( _listEntry, id );
    }
} // namespace sw
