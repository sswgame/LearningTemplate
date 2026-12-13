#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderSourceRecord.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"

namespace sw
{
    namespace
    {
        struct ShaderSourceRecordInternal
        {
            static constexpr FormatDesc kFormat{ "SWSR" };
            /** @brief 입력 하나가 파일에서 차지하는 최소 바이트입니다(종류 1 + 글 길이 둘 8 + 해시 있음 1 + 해시 8). */
            static constexpr size_t kMinInputBytes = 18;
            /** @brief 동작 하나가 파일에서 차지하는 바이트입니다(키 8 + 해시 8 + 번호 4). */
            static constexpr size_t kEntryBytes = 20;

            [[nodiscard]] static bool readInput( ByteReader& reader, CookInput& outInput )
            {
                const uint8 kind = reader.readUint8();
                if ( kind > static_cast<uint8>( CookInputKind::Listing ) )
                    return false;
                outInput._kind        = static_cast<CookInputKind>( kind );
                outInput._source      = reader.readString();
                outInput._extension   = reader.readString();
                const uint8  presence = reader.readUint8(); // 찾지 못한 입력은 해시가 없다 — 해시 0 은 값이라 따로 적는다
                const uint64 hash     = reader.readUint64();
                if ( presence > 1 )
                    return false;
                outInput._contentHash = presence == 1 ? optional<uint64>{ hash } : optional<uint64>{};
                return reader.hasFailed() == false;
            }
        };
    } // namespace

    ShaderSourceRecord::ShaderSourceRecord()
        : _listInputList{}
        , _mapEntry{}
    {
    }

    void ShaderSourceRecord::add( uint64 actionKey, uint64 bytecodeHash, const vector<CookInput>& listInput )
    {
        // 목록이 몇 개뿐이라 내용을 바로 견준다. 해시 색인을 두면 read 뒤에 다시 지어야 하는 파생 값이 생긴다.
        uint32 index = 0;
        while ( index < _listInputList.size() && ( _listInputList[index] == listInput ) == false )
        {
            ++index;
        }
        if ( index == _listInputList.size() )
            _listInputList.push_back( listInput );
        _mapEntry.insert_or_assign( actionKey, Entry{ bytecodeHash, index } );
    }

    void ShaderSourceRecord::addFresh( const ShaderSourceRecord& other, const vector<uint8>& listFresh )
    {
        for ( const auto& [actionKey, entry] : other._mapEntry )
        {
            if ( listFresh[entry._inputListIndex] != 0 )
                add( actionKey, entry._bytecodeHash, other._listInputList[entry._inputListIndex] );
        }
    }

    const ShaderSourceRecord::Entry* ShaderSourceRecord::find( uint64 actionKey ) const
    {
        const auto iter = _mapEntry.find( actionKey );
        return iter != _mapEntry.end() ? &iter->second : nullptr;
    }

    void ShaderSourceRecord::write( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        ShaderSourceRecordInternal::kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint32( static_cast<uint32>( _listInputList.size() ) );
        for ( const vector<CookInput>& listInput : _listInputList )
        {
            writer.writeUint32( static_cast<uint32>( listInput.size() ) );
            for ( const CookInput& input : listInput )
            {
                writer.writeUint8( static_cast<uint8>( input._kind ) );
                writer.writeString( input._source );
                writer.writeString( input._extension );
                writer.writeUint8( input._contentHash.has_value() ? 1 : 0 );
                writer.writeUint64( input._contentHash.has_value() ? *input._contentHash : 0 );
            }
        }
        vector<uint64> listActionKey;
        listActionKey.reserve( _mapEntry.size() );
        for ( const auto& [actionKey, entry] : _mapEntry )
        {
            listActionKey.push_back( actionKey );
        }
        VectorUtil::sort( listActionKey );
        writer.writeUint32( static_cast<uint32>( listActionKey.size() ) );
        for ( const uint64 actionKey : listActionKey )
        {
            const Entry& entry = *find( actionKey );
            writer.writeUint64( actionKey );
            writer.writeUint64( entry._bytecodeHash );
            writer.writeUint32( entry._inputListIndex );
        }
    }

    bool ShaderSourceRecord::read( const vector<uint8>& bytes )
    {
        using Internal = ShaderSourceRecordInternal;
        return StagedRead::into( *this, [&]( ShaderSourceRecord& staged )
        {
            ByteReader reader{ bytes.data(), bytes.size() };
            // 캐시라 다른 판은 로그 없이 미스다(쿠킹 기록과 같다).
            if ( Internal::kFormat.check( reader ).has_value() == false )
                return false;
            const bool   bLists     = reader.readCountedList( staged._listInputList, sizeof( uint32 ), [&reader]( vector<CookInput>& outList )
                  { return reader.readCountedList( outList, Internal::kMinInputBytes, [&reader]( CookInput& outInput )
                    { return Internal::readInput( reader, outInput ); } ); } );
            const uint32 entryCount = bLists ? reader.readCount( Internal::kEntryBytes ) : 0;
            for ( uint32 index = 0; index < entryCount; ++index )
            {
                const uint64 actionKey = reader.readUint64();
                Entry        entry;
                entry._bytecodeHash   = reader.readUint64();
                entry._inputListIndex = reader.readUint32();
                if ( entry._inputListIndex >= staged._listInputList.size() )
                    return false;
                staged._mapEntry.emplace( actionKey, entry );
            }
            return bLists && reader.isFullyRead();
        } );
    }

    string ShaderSourceRecord::makeKeyDescription( string_view source, string_view target, uint64 toolchainDigest, uint64 sourceHash )
    {
        string description;
        description.append( "Shader source record\nsource=" ).append( source ).append( "\ntarget=" ).append( target ).append( "\ntoolchain=" ).append( to_string( toolchainDigest ) );
        description.append( "\nsourceHash=" ).append( to_string( sourceHash ) ).append( "\n" );
        return description;
    }
} // namespace sw
