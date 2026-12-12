#include "pch.h"

#include "Engine/Serialization/Serializer/Archive.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/Serialization/VarIntUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Serialization/Serializer/SecretText.h"
#include "Engine/Serialization/Serializer/SerializerTranscode.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Compression/CompressionStream.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    void Archive::writeFormatHead( const FormatDesc& format )
    {
        *this << format._tag << format._version;
    }

    expected<void> Archive::validateFormatHead( const FormatDesc& format )
    {
        uint32 tag     = 0;
        uint32 version = 0;
        *this >> tag >> version;
        if ( isError() )
            return unexpected( Error{ ErrorKind::InvalidArgument, FormatDesc::kHeadCutReason } );
        return format.check( tag, version );
    }

    bool Archive::readFormatHead( const FormatDesc& format, string_view sourceName )
    {
        return FormatDesc::report( validateFormatHead( format ), sourceName );
    }

    Archive::Archive()
        : _stringPool{}
        , _bytes{}
        , _pBorrowed{ nullptr }
        , _dataSize{ 0 }
        , _offset{ 0 }
        , _bReadMode{ SW_FALSE }
        , _bError{ SW_FALSE }
        , _bSecret{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    Archive Archive::makeSecret()
    {
        Archive archive;
        archive._bSecret = SW_TRUE;
        return archive;
    }

    Archive::Archive( const AbsolutePath& fileName, bool bReadMode )
        : _stringPool{}
        , _bytes{}
        , _pBorrowed{ nullptr }
        , _dataSize{ 0 }
        , _offset{ 0 }
        , _bReadMode{ bReadMode ? static_cast<uint8>( SW_TRUE ) : static_cast<uint8>( SW_FALSE ) }
        , _bError{ SW_FALSE }
        , _bSecret{ SW_FALSE }
        , _reserved{ 0 }
    {
        if ( bReadMode )
        {
            // 파일 입구는 디스크 경로만 받는다 — `saveToFile` 이 쓴 곳과 같은 규칙이다. 에셋 id 는 부르는 쪽이 `AssetIO::readBinaryAsset`
            // 로 바이트를 읽어 버퍼 생성자로 넘긴다. 예전에는 디스크를 먼저 보고 없으면 에셋 id 로 다시 찾아, 두 종류의 경로가 한 입구로 들어왔다.
            const bool bLoaded = fileName.empty() == false && AssetIO::readBinaryFile( fileName, _bytes );
            if ( bLoaded )
                _dataSize = _bytes.size();
            else
                _bError = SW_TRUE;
        }
    }

    Archive::Archive( const uint8* pData, uint64 size )
        : _stringPool{}
        , _bytes{}
        , _pBorrowed{ pData }
        , _dataSize{ size }
        , _offset{ 0 }
        , _bReadMode{ SW_TRUE }
        , _bError{ SW_FALSE }
        , _bSecret{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    Archive::~Archive()
    {
        wipeIfSecret();
    }

    Archive& Archive::operator=( Archive&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        wipeIfSecret();
        const bool bWasSecret = _bSecret != 0;
        _stringPool           = std::move( other._stringPool );
        _bytes                = std::move( other._bytes );
        _pBorrowed            = other._pBorrowed;
        _dataSize             = other._dataSize;
        _offset               = other._offset;
        _bReadMode            = other._bReadMode;
        _bError               = other._bError;
        _bSecret              = ( bWasSecret || other._bSecret != 0 ) ? SW_TRUE : SW_FALSE; // 한 번 비밀이면 비밀로 남는다(`BitWriter` 대입과 같다)
        other._bytes.clear();
        other._pBorrowed = nullptr;
        other._dataSize  = 0;
        other._offset    = 0;
        return *this;
    }

    void Archive::reserveBytes( size_t size )
    {
        if ( _bSecret != 0 )
            SecretBuffer::grow( _bytes, size );
    }

    void Archive::wipeIfSecret()
    {
        if ( _bSecret != 0 && _bytes.empty() == false )
            Memory::secureZero( _bytes.data(), _bytes.size() );
    }

    Archive Archive::createReadView() const
    {
        Archive view( getData(), _dataSize );
        view._offset = _offset;
        view._bError = _bError;
        return view;
    }

    void Archive::copyBorrowedBytes()
    {
        if ( _pBorrowed == nullptr )
            return;
        wipeIfSecret();
        _bytes.clear();
        reserveBytes( _dataSize );
        _bytes.insert( _bytes.end(), _pBorrowed, _pBorrowed + _dataSize );
        _pBorrowed = nullptr;
    }

    void Archive::writeData( vector<uint8>& outListDestination ) const
    {
        const uint8* pData = getData();
        outListDestination.clear();
        if ( pData != nullptr )
            outListDestination.insert( outListDestination.end(), pData, pData + _dataSize );
    }

    bool Archive::setOffset( uint64 offset )
    {
        if ( offset > _dataSize )
            return false;
        _offset = offset;
        return true;
    }

    void Archive::setReadModeAndResetPosition( const bool bSetReadMode )
    {
        _bReadMode = bSetReadMode ? SW_TRUE : SW_FALSE;
        _bError    = SW_FALSE;
        _offset    = 0;
    }

    void Archive::resetForWrite()
    {
        if ( _stringPool.empty() == false )
            _stringPool.clear();
        wipeIfSecret();
        _bytes.clear();
        _pBorrowed = nullptr;
        _dataSize  = 0;
        _offset    = 0;
        _bReadMode = SW_FALSE;
        _bError    = SW_FALSE;
    }

    bool Archive::saveToFile( const AbsolutePath& fileName ) const
    {
        if ( _dataSize > 0 )
            return FileUtil::writeFile( fileName, getData(), _dataSize ).has_value();
        return false;
    }

    void Archive::writeBytes( const void* pBuffer, uint64 byteSize )
    {
        if ( pBuffer == nullptr || byteSize == 0 )
            return;

        copyBorrowedBytes();
        const uint8* pBytes = static_cast<const uint8*>( pBuffer );
        reserveBytes( _bytes.size() + byteSize );
        _bytes.insert( _bytes.end(), pBytes, pBytes + byteSize );
        _dataSize = _bytes.size();
    }

    bool Archive::readBytes( void* pOutBuffer, uint64 byteSize )
    {
        const bool bInvalidReadRequest = pOutBuffer == nullptr || byteSize == 0 || getData() == nullptr;
        if ( bInvalidReadRequest )
        {
            if ( byteSize > 0 )
                _bError = SW_TRUE;
            return false;
        }

        // 뺄셈으로 비교한다. `_offset + byteSize` 는 `byteSize` 가 클 때 넘쳐서 작아지고
        // 그대로 검사를 통과한다. `_offset <= _dataSize` 는 항상 참이다(위치는 검사를 통과한
        // 뒤에만 나아간다). 길이가 `uint32` 인 경로들은 넘칠 수 없지만 이 함수는 `uint64` 를 받는다.
        if ( byteSize > _dataSize - _offset )
        {
            _bError = SW_TRUE;
            return false;
        }

        Memory::copy( pOutBuffer, getData() + _offset, byteSize );
        _offset += byteSize;
        return true;
    }

    const uint8* Archive::readBytesView( uint64 byteSize )
    {
        // 뺄셈으로 비교한다. `readBytes` · `readSubArchive` 와 같은 이유다. `_offset + byteSize` 는 `byteSize` 가 클 때 **넘쳐서
        // 작아지고** 그대로 검사를 통과하며, 그러면 부르는 쪽이 버퍼 밖을 `byteSize` 만큼 읽는다.
        // 길이가 `uint32` 인 경로들은 넘칠 수 없지만 이 함수는 `uint64` 를 받는다.
        if ( getData() == nullptr || byteSize > _dataSize - _offset )
        {
            _bError = SW_TRUE;
            return nullptr;
        }

        const uint8* pResult = getData() + _offset;
        _offset += byteSize;
        return pResult;
    }

    void Archive::writeString( string_view str )
    {
        *this << str;
    }

    string Archive::readString()
    {
        string text;
        *this >> text;
        return text;
    }

    string_view Archive::readStringView()
    {
        uint32 byteCount{ 0 };
        ( *this ) >> byteCount;
        if ( _bError == SW_TRUE || byteCount == 0 )
            return {};
        if ( getData() == nullptr || byteCount > _dataSize - _offset )
        {
            _bError = SW_TRUE;
            return {};
        }
        const string_view view{ reinterpret_cast<const utf8*>( getData() + _offset ), byteCount };
        _offset += byteCount;
        return view;
    }

    Archive Archive::readSubArchive( uint64 byteSize )
    {
        if ( getData() == nullptr || byteSize > _dataSize - _offset )
        {
            _bError = SW_TRUE;
            Archive failedArchive( nullptr, 0 );
            failedArchive.setError();
            return failedArchive;
        }

        const uint8* pSubData = getData() + _offset;
        _offset += byteSize;
        return Archive( pSubData, byteSize );
    }

    uint32 Archive::readCount( uint32 minBytesPerElement )
    {
        uint32 count = 0;
        ( *this ) >> count;
        if ( _bError == SW_TRUE )
            return 0;
        if ( ReadLimits::canHoldCount( count, minBytesPerElement, getRemainingBytes() ) == false )
        {
            _bError = SW_TRUE;
            return 0;
        }
        return count;
    }

    void Archive::writeSection( const void* pData, uint64 byteSize )
    {
        // 잘라 쓰면 길이와 본문이 어긋나 읽는 쪽이 다음 칸을 본문으로 읽는다.
        const optional<uint32> length = narrowLength<uint32>( byteSize );
        if ( length.has_value() == false )
        {
            _bError = SW_TRUE;
            return;
        }
        ( *this ) << *length;
        if ( pData != nullptr && byteSize > 0 )
            writeBytes( pData, byteSize );
    }

    bool Archive::readSection( vector<uint8>& outBytes )
    {
        uint32 size = 0;
        ( *this ) >> size;
        if ( _bError == SW_TRUE )
            return false;

        if ( size == 0 )
        {
            outBytes.clear();
            return true;
        }

        if ( size > _dataSize - _offset )
        {
            _bError = SW_TRUE;
            outBytes.clear();
            return false;
        }

        outBytes.resize( size );
        return readBytes( outBytes.data(), size );
    }

    uint32 Archive::computeChecksum() const
    {
        if ( getData() == nullptr || _dataSize == 0 )
            return 0;

        return Hash::compute<HashAlgorithm::CRC32>( getData(), _dataSize );
    }

    void Archive::writeChecksum()
    {
        uint32 checksum = computeChecksum();
        ( *this ) << checksum;
    }

    bool Archive::validateChecksum() const
    {
        if ( _dataSize < sizeof( uint32 ) || getData() == nullptr )
            return false;

        uint32 storedChecksum = 0;
        Memory::copy( &storedChecksum, getData() + _dataSize - sizeof( uint32 ), sizeof( uint32 ) );
        const uint32 computed = Hash::compute<HashAlgorithm::CRC32>( getData(), _dataSize - sizeof( uint32 ) );
        return storedChecksum == computed;
    }

    Archive& Archive::operator<<( bool data )
    {
        return ( *this ) << static_cast<uint8>( data ? 1 : 0 );
    }

    Archive& Archive::operator<<( uint8 data )
    {
        writeBytes( &data, sizeof( uint8 ) );
        return *this;
    }

    Archive& Archive::operator<<( uint16 data )
    {
        writeBytes( &data, sizeof( uint16 ) );
        return *this;
    }

    Archive& Archive::operator<<( uint32 data )
    {
        writeBytes( &data, sizeof( uint32 ) );
        return *this;
    }

    Archive& Archive::operator<<( uint64 data )
    {
        writeBytes( &data, sizeof( uint64 ) );
        return *this;
    }

    Archive& Archive::operator<<( int8 data )
    {
        writeBytes( &data, sizeof( int8 ) );
        return *this;
    }

    Archive& Archive::operator<<( int16 data )
    {
        writeBytes( &data, sizeof( int16 ) );
        return *this;
    }

    Archive& Archive::operator<<( int32 data )
    {
        writeBytes( &data, sizeof( int32 ) );
        return *this;
    }

    Archive& Archive::operator<<( int64 data )
    {
        writeBytes( &data, sizeof( int64 ) );
        return *this;
    }

    Archive& Archive::operator<<( float32 data )
    {
        writeBytes( &data, sizeof( float32 ) );
        return *this;
    }

    Archive& Archive::operator<<( float64 data )
    {
        writeBytes( &data, sizeof( float64 ) );
        return *this;
    }

    Archive& Archive::operator<<( string_view data )
    {
        writeSection( data.data(), data.length() );
        return *this;
    }

    Archive& Archive::operator<<( const vector<uint8>& bytes )
    {
        writeSection( bytes.data(), bytes.size() );
        return *this;
    }

    Archive& Archive::operator<<( const float2& data )
    {
        writeBytes( &data, sizeof( float2 ) );
        return *this;
    }

    Archive& Archive::operator<<( const float3& data )
    {
        writeBytes( &data, sizeof( float3 ) );
        return *this;
    }

    Archive& Archive::operator<<( const float4& data )
    {
        writeBytes( &data, sizeof( float4 ) );
        return *this;
    }

    Archive& Archive::operator<<( const float4x4& data )
    {
        writeBytes( &data, sizeof( float4x4 ) );
        return *this;
    }

    void Archive::readLatched( void* pOutBuffer, uint64 byteSize )
    {
        (void)readBytes( pOutBuffer, byteSize ); // 실패는 _bError 에 남는다 — 이 함수가 결과를 버리는 유일한 자리다(선언 설명)
    }

    // 아래 읽기 연산자들은 `readLatched` 로 읽는다 — 실패는 끈적한 오류 상태(`isError`)에 남는다.
    Archive& Archive::operator>>( bool& outData )
    {
        uint8 byte = 0;
        readLatched( &byte, sizeof( uint8 ) );
        if ( byte > 1 )
            _bError = SW_TRUE;
        outData = byte == 1;
        return *this;
    }

    Archive& Archive::operator>>( uint8& outData )
    {
        readLatched( &outData, sizeof( uint8 ) );
        return *this;
    }

    Archive& Archive::operator>>( uint16& outData )
    {
        readLatched( &outData, sizeof( uint16 ) );
        return *this;
    }

    Archive& Archive::operator>>( uint32& outData )
    {
        readLatched( &outData, sizeof( uint32 ) );
        return *this;
    }

    Archive& Archive::operator>>( uint64& outData )
    {
        readLatched( &outData, sizeof( uint64 ) );
        return *this;
    }

    Archive& Archive::operator>>( int8& outData )
    {
        readLatched( &outData, sizeof( int8 ) );
        return *this;
    }

    Archive& Archive::operator>>( int16& outData )
    {
        readLatched( &outData, sizeof( int16 ) );
        return *this;
    }

    Archive& Archive::operator>>( int32& outData )
    {
        readLatched( &outData, sizeof( int32 ) );
        return *this;
    }

    Archive& Archive::operator>>( int64& outData )
    {
        readLatched( &outData, sizeof( int64 ) );
        return *this;
    }

    void Archive::readFiniteFloats( float32* pOutValue, uint32 count )
    {
        if ( readBytes( pOutValue, sizeof( float32 ) * count ) == false )
            return;
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( MathUtil::isFinite( pOutValue[index] ) )
                continue;
            for ( uint32 clearIndex = 0; clearIndex < count; ++clearIndex )
            {
                pOutValue[clearIndex] = 0.0f;
            }
            _bError = SW_TRUE;
            return;
        }
    }

    Archive& Archive::operator>>( float32& outData )
    {
        readFiniteFloats( &outData, 1 );
        return *this;
    }

    Archive& Archive::operator>>( float64& outData )
    {
        readLatched( &outData, sizeof( float64 ) );
        if ( _bError == SW_FALSE && MathUtil::isFinite( outData ) == false )
        {
            outData = 0.0;
            _bError = SW_TRUE;
        }
        return *this;
    }

    Archive& Archive::operator>>( string& outData )
    {
        uint32 byteCount{ 0 };
        ( *this ) >> byteCount;
        if ( _bError == SW_TRUE )
        {
            outData.clear();
            return *this;
        }

        if ( byteCount > 0 )
        {
            if ( getData() == nullptr || byteCount > _dataSize - _offset )
            {
                _bError = SW_TRUE;
                outData.clear();
                return *this;
            }
            outData.resize( byteCount );
            readLatched( outData.data(), byteCount ); // 남은 길이를 위에서 확인했다 — 실패하지 않는다
        }
        else
        {
            outData.clear();
        }
        return *this;
    }

    Archive& Archive::operator>>( vector<uint8>& outBytes )
    {
        uint32 byteCount{ 0 };
        ( *this ) >> byteCount;
        if ( _bError == SW_TRUE )
        {
            outBytes.clear();
            return *this;
        }

        if ( byteCount > 0 )
        {
            if ( getData() == nullptr || byteCount > _dataSize - _offset )
            {
                _bError = SW_TRUE;
                outBytes.clear();
                return *this;
            }
            outBytes.resize( byteCount );
            readLatched( outBytes.data(), byteCount ); // 남은 길이를 위에서 확인했다 — 실패하지 않는다
        }
        else
        {
            outBytes.clear();
        }
        return *this;
    }

    Archive& Archive::operator>>( float2& outData )
    {
        readFiniteFloats( &outData._x, 2 );
        return *this;
    }

    Archive& Archive::operator>>( float3& outData )
    {
        readFiniteFloats( &outData._x, 3 );
        return *this;
    }

    Archive& Archive::operator>>( float4& outData )
    {
        readFiniteFloats( &outData._x, 4 );
        return *this;
    }

    Archive& Archive::operator>>( float4x4& outData )
    {
        static_assert( sizeof( float4x4 ) == sizeof( float32 ) * 16, "the matrix is read as sixteen floats" );
        readFiniteFloats( reinterpret_cast<float32*>( &outData ), 16 );
        return *this;
    }

    bool Archive::writeCompressedSection( const void* pData, uint64 byteSize, CompressionCodecKind codecType )
    {
        if ( pData == nullptr || byteSize == 0 )
        {
            writeSection( nullptr, 0 );
            return true;
        }

        vector<uint8> compressedBytes;
        if ( CompressionStream::compressBuffer( pData, byteSize, compressedBytes, codecType ) == false )
        {
            _bError = SW_TRUE;
            return false;
        }

        writeSection( compressedBytes.data(), compressedBytes.size() );
        return isOk();
    }

    bool Archive::readCompressedSection( vector<uint8>& outBytes )
    {
        vector<uint8> compressedBytes;
        if ( readSection( compressedBytes ) == false )
            return false;

        if ( compressedBytes.empty() )
        {
            outBytes.clear();
            return true;
        }

        if ( CompressionStream::decompressBuffer( compressedBytes.data(), compressedBytes.size(), outBytes ) == false )
        {
            _bError = SW_TRUE;
            outBytes.clear();
            return false;
        }

        return true;
    }

    bool Archive::serializeObject( const void* pInstance, const TypeInfo& typeInfo, const SerializeFormat format, const SerializeWriteParams& params,
                                   const SerializeContext& context )
    {
        if ( pInstance == nullptr )
        {
            _bError = SW_TRUE;
            return false;
        }
        const CompressionCodecKind codec = params.getCompression();
        if ( format != SerializeFormat::Binary && codec != CompressionCodecKind::None )
        {
            SW_LOG_ERROR_ID( "Archive.TextCompression", "Archive object compression is for the binary format only - text objects are written as plain text" );
            _bError = SW_TRUE;
            return false;
        }
        // 압축 버퍼는 지우는 블록이 아니고, 비밀과 아는 글을 함께 압축하면 길이로 비밀이 드러난다(CRIME).
        if ( _bSecret != 0 && codec != CompressionCodecKind::None )
        {
            SW_LOG_ERROR_ID( "Archive.SecretCompression", "A secret archive does not compress objects - write it uncompressed" );
            _bError = SW_TRUE;
            return false;
        }

        switch ( format )
        {
            case SerializeFormat::Binary:
            {
                // 임시 버퍼에 쓴 뒤 섹션으로 옮긴다 — 실패한 쓰기가 반쯤 쓴 바이트를 아카이브에 남기지 않는다. 비밀 아카이브면 그 버퍼가 지우는 블록이다.
                vector<uint8>              plain;
                SecretBytes                secret;
                const vector<uint8>* const pBytes = BinarySerializer::serializeForArchive( *this, pInstance, typeInfo, plain, secret, params, context );
                if ( pBytes == nullptr )
                {
                    _bError = SW_TRUE;
                    return false;
                }
                ( *this ) << CompressionCodecKindInfo::toByte( codec );
                if ( codec != CompressionCodecKind::None )
                    return writeCompressedSection( pBytes->data(), pBytes->size(), codec );
                writeSection( pBytes->data(), pBytes->size() );
                return isOk();
            }
            case SerializeFormat::JSON:
            {
                const expected<string> jsonString = JSONSerializer::serialize( pInstance, typeInfo, params, context );
                if ( jsonString.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "Archive.JSONNotWritable", "Archive JSON object could not be written: %# (%#)", jsonString.error().message(), jsonString.error().detail() );
                    _bError = SW_TRUE;
                    return false;
                }
                ( *this ) << *jsonString;
                return isOk();
            }
            case SerializeFormat::XML:
            {
                // XML 쓰기는 실패를 빈 글로 알린다(루트 요소가 있어 성공한 글은 비지 않는다). 그대로 쓰면 저장은 성공하고 로드에서 터진다.
                const string xmlString = XMLSerializer::serialize( pInstance, typeInfo, params, context );
                if ( xmlString.empty() )
                {
                    SW_LOG_ERROR_ID( "Archive.XMLNotWritable", "Archive XML object could not be written: %# (the serializer returned no text)", typeInfo._name.c_str() );
                    _bError = SW_TRUE;
                    return false;
                }
                ( *this ) << xmlString;
                return isOk();
            }
        }
        _bError = SW_TRUE;
        return false;
    }

    bool Archive::deserializeObject( void* pInstance, const TypeInfo& typeInfo, const SerializeFormat format, const SerializeReadParams& params,
                                     const SerializeContext& context )
    {
        if ( pInstance == nullptr )
        {
            _bError = SW_TRUE;
            return false;
        }

        if ( format == SerializeFormat::Binary )
        {
            uint8 codecByte = 0;
            ( *this ) >> codecByte;
            CompressionCodecKind codec = CompressionCodecKind::None;
            if ( _bError == SW_TRUE || CompressionCodecKindInfo::tryFromByte( codecByte, codec ) == false )
            {
                _bError = SW_TRUE;
                return false;
            }
            // 압축하지 않은 섹션은 제자리에서 읽는다. 사본을 만들면 비밀 칸을 품은 본문(판 올림 단계가 읽는 옛 본문)이 지우지 않는 버퍼에 남는다.
            vector<uint8> decompressed;
            size_t        sectionSize = 0;
            const uint8*  pSection    = nullptr;
            if ( codec == CompressionCodecKind::None )
            {
                uint32 writtenSize = 0;
                ( *this ) >> writtenSize;
                sectionSize = writtenSize;
                pSection    = _bError == SW_FALSE && writtenSize > 0 ? readBytesView( writtenSize ) : nullptr;
            }
            else if ( readCompressedSection( decompressed ) )
            {
                pSection    = decompressed.data();
                sectionSize = decompressed.size();
            }
            const bool bRead = pSection != nullptr && sectionSize > 0 && BinarySerializer::deserialize( pInstance, typeInfo, pSection, sectionSize, params, context ).isRead();
            if ( bRead == false )
                _bError = SW_TRUE; // 객체 읽기 실패도 끈적한 오류다 — 반환값만 보고 뒤 칸을 이어 읽는 쪽이 어긋난 바이트를 값으로 받지 않게
            return bRead;
        }

        string text;
        ( *this ) >> text;
        const bool bRead = _bError == SW_FALSE && text.empty() == false &&
                           ( format == SerializeFormat::JSON ? JSONSerializer::deserialize( pInstance, typeInfo, text, params, context ).isRead()
                                                             : XMLSerializer::deserialize( pInstance, typeInfo, text, params, context ).isRead() );
        if ( bRead == false )
            _bError = SW_TRUE;
        return bRead;
    }

    bool Archive::convertToBinary( string_view text, const SerializeFormat format, const TypeInfo& typeInfo )
    {
        if ( text.empty() || typeInfo._size == 0 )
        {
            _bError = SW_TRUE;
            return false;
        }

        vector<uint8> outBytes;
        if ( SerializerTranscode::transcodeToBinary( text, format, typeInfo, outBytes ) == false )
        {
            _bError = SW_TRUE;
            return false;
        }

        writeBytes( outBytes.data(), outBytes.size() );
        return true;
    }

    string Archive::convertFromBinary( const TypeInfo& typeInfo, const SerializeFormat format, const SerializeWriteParams& params )
    {
        const bool bNothingToConvert = getData() == nullptr || _offset >= _dataSize || typeInfo._size == 0;
        if ( bNothingToConvert )
            return {};

        return SerializerTranscode::transcodeFromBinary( getData() + _offset, _dataSize - _offset, typeInfo, format, params );
    }

    void Archive::writeVarUint( uint64 value )
    {
        copyBorrowedBytes();
        reserveBytes( _bytes.size() + VarIntUtil::kMaxVarUint64Bytes );
        VarIntUtil::encodeVarUint64( value, _bytes );
        _dataSize = _bytes.size();
        _offset   = _dataSize;
    }

    void Archive::writeVarInt( int64 value )
    {
        copyBorrowedBytes();
        reserveBytes( _bytes.size() + VarIntUtil::kMaxVarUint64Bytes );
        VarIntUtil::encodeVarInt64( value, _bytes );
        _dataSize = _bytes.size();
        _offset   = _dataSize;
    }

    template <>
    uint64 Archive::readVarUint<uint64>()
    {
        uint64     value        = 0;
        const bool bNoBytesLeft = getData() == nullptr || _offset >= _dataSize;
        if ( _bError == SW_TRUE || bNoBytesLeft ) // 실패는 끈적하다 — 실패 뒤의 읽기도 0 이다(`ByteReader` 와 같다)
        {
            _bError = SW_TRUE;
            return 0;
        }
        size_t inoutOffset = static_cast<size_t>( _offset );
        if ( VarIntUtil::decodeVarUint64( getData(), static_cast<size_t>( _dataSize ), inoutOffset, value ) == false )
        {
            _bError = SW_TRUE;
            return 0;
        }
        _offset = inoutOffset;
        return value;
    }

    template <>
    uint32 Archive::readVarUint<uint32>()
    {
        // 범위 밖을 조용히 자르지 않는다. 자르면 망가진 아카이브가 **거부되는 대신 엉뚱하게
        // 읽힌다.** readPooledString 의 `poolID >= getCount()` 검사는 0x1'0000'0000+n 이 n 으로
        // 잘린 뒤라 통과해 버린다. 되감을 오프셋이 있으므로 읽기 전 자리를 기억해 둔다.
        const uint64 startOffset = _offset;
        const uint64 value64     = readVarUint<uint64>();
        if ( _bError == SW_TRUE )
            return 0;
        const optional<uint32> value = narrowLength<uint32>( value64 );
        if ( value.has_value() == false )
        {
            _offset = startOffset;
            _bError = SW_TRUE;
            return 0;
        }
        return *value;
    }

    template <>
    int64 Archive::readVarInt<int64>()
    {
        int64      value        = 0;
        const bool bNoBytesLeft = getData() == nullptr || _offset >= _dataSize;
        if ( _bError == SW_TRUE || bNoBytesLeft ) // 실패는 끈적하다 — 실패 뒤의 읽기도 0 이다(`ByteReader` 와 같다)
        {
            _bError = SW_TRUE;
            return 0;
        }
        size_t inoutOffset = static_cast<size_t>( _offset );
        if ( VarIntUtil::decodeVarInt64( getData(), static_cast<size_t>( _dataSize ), inoutOffset, value ) == false )
        {
            _bError = SW_TRUE;
            return 0;
        }
        _offset = inoutOffset;
        return value;
    }

    template <>
    int32 Archive::readVarInt<int32>()
    {
        const uint64 startOffset = _offset;
        const int64  value64     = readVarInt<int64>();
        if ( _bError == SW_TRUE )
            return 0;
        int32 value = 0;
        if ( VarIntUtil::narrowToInt32( value64, value ) == false )
        {
            _offset = startOffset;
            _bError = SW_TRUE;
            return 0;
        }
        return value;
    }

    void Archive::writePooledString( string_view str )
    {
        const uint32 poolID = _stringPool.internString( str );
        writeVarUint( static_cast<uint64>( poolID ) );
    }

    string Archive::readPooledString()
    {
        const uint64 poolID = readVarUint();
        if ( _bError == SW_TRUE || poolID >= _stringPool.getCount() )
        {
            _bError = SW_TRUE;
            return {};
        }
        const string_view text = _stringPool.getString( static_cast<uint32>( poolID ) );
        return string{ text.data(), text.size() };
    }

    void Archive::saveStringPool()
    {
        _stringPool.save( *this );
    }

    bool Archive::loadStringPool()
    {
        const bool bOk = _stringPool.load( *this );
        if ( bOk == false )
            _bError = SW_TRUE;
        return bOk;
    }
} // namespace sw
