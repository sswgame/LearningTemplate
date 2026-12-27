#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceRecord.h"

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
            /** @brief 동작 하나가 파일에서 차지하는 바이트입니다(키 8 + 해시 8 + 번호 4). */
            static constexpr size_t kEntryBytes = 20;
        };
    } // namespace

    ShaderSourceRecord::ShaderSourceRecord()
        : _inputLists{}
        , _entryMap{}
    {
    }

    void ShaderSourceRecord::add( uint64 actionKey, uint64 bytecodeHash, const vector<CookInput>& inputs )
    {
        // 목록이 몇 개뿐이라 내용을 바로 견준다. 해시 색인을 두면 read 뒤에 다시 지어야 하는 파생 값이 생긴다.
        const optional<uint32> found = VectorUtil::findIndex<uint32>( _inputLists, inputs );
        if ( found.has_value() == false )
            _inputLists.push_back( inputs );
        _entryMap.insert_or_assign( actionKey, Entry{ bytecodeHash, found.has_value() ? *found : static_cast<uint32>( _inputLists.size() - 1 ) } );
    }

    void ShaderSourceRecord::addFresh( const ShaderSourceRecord& other, const vector<uint8>& freshList )
    {
        for ( const auto& [actionKey, entry] : other._entryMap )
        {
            if ( freshList[entry._inputListIndex] != 0 )
                add( actionKey, entry._bytecodeHash, other._inputLists[entry._inputListIndex] );
        }
    }

    const ShaderSourceRecord::Entry* ShaderSourceRecord::find( uint64 actionKey ) const
    {
        const auto iter = _entryMap.find( actionKey );
        return iter != _entryMap.end() ? &iter->second : nullptr;
    }

    void ShaderSourceRecord::write( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        ShaderSourceRecordInternal::kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint32( static_cast<uint32>( _inputLists.size() ) );
        for ( const vector<CookInput>& inputs : _inputLists )
        {
            writer.writeUint32( static_cast<uint32>( inputs.size() ) );
            for ( const CookInput& input : inputs )
            {
                input.write( writer );
            }
        }
        vector<uint64> actionKeys;
        actionKeys.reserve( _entryMap.size() );
        for ( const auto& [actionKey, entry] : _entryMap )
        {
            actionKeys.push_back( actionKey );
        }
        VectorUtil::sort( actionKeys );
        writer.writeUint32( static_cast<uint32>( actionKeys.size() ) );
        for ( const uint64 actionKey : actionKeys )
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
            const bool   bLists     = reader.readCountedList( staged._inputLists, sizeof( uint32 ), [&reader]( vector<CookInput>& outList )
            { return reader.readCountedList( outList, CookInput::kMinBinaryBytes, [&reader]( CookInput& outInput )
              { return outInput.read( reader ); } ); } );
            const uint32 entryCount = bLists ? reader.readCount( Internal::kEntryBytes ) : 0;
            for ( uint32 index = 0; index < entryCount; ++index )
            {
                const uint64 actionKey = reader.readUint64();
                Entry        entry;
                entry._bytecodeHash   = reader.readUint64();
                entry._inputListIndex = reader.readUint32();
                if ( entry._inputListIndex >= staged._inputLists.size() )
                    return false;
                staged._entryMap.emplace( actionKey, entry );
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
