#include "pch.h"

#include "Engine/Data/Content/Pack/PackReader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/array.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Compression/CompressionStream.h"
#include "Foundation/Compression/ICompressionCodec.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    /**
     * @brief 항목 하나의 원본 범위를 읽고 풀 때 필요한 것 — 잠금 안에서 찍어 두고 잠금 밖에서 씁니다. 걸친 블록 줄을 사본으로 든다(비동기 완료가 리더보다 오래 산다).
     */
    struct PackReader::PackReadPlan
    {
        uint64                         _storedOffset{ 0 };     ///< 첫 블록의 저장 바이트가 파일에서 시작하는 자리
        uint32                         _storedBegin{ 0 };      ///< 첫 블록의 저장 바이트가 항목 안에서 시작하는 자리(앞 블록의 누적 끝)
        uint32                         _firstBlockIndex{ 0 };  ///< 항목 안 첫 블록 번호
        uint32                         _uncompressedSize{ 0 }; ///< 항목의 원본 크기(마지막 블록의 크기를 정한다)
        uint32                         _blockSize{ 0 };
        uint32                         _sliceOffset{ 0 }; ///< 푼 블록들 안에서 돌려줄 범위의 시작
        uint32                         _sliceSize{ 0 };   ///< 돌려줄 크기
        CompressionCodecType           _compression{ CompressionCodecType::None };
        bool                           _bVerifyCRC{ false };
        vector<PackBlockEntryOnDisk>   _listBlock;       ///< 걸친 블록 줄
        vector<PackDigest>             _listBlockDigest; ///< 걸친 블록의 요약. 신뢰를 받아 연 팩만 든다
        shared_ptr<DigestProviderSlot> _pDigestSlot;     ///< 신뢰를 받아 연 팩만 든다. 완료가 제공자보다 늦을 수 있어 맨 제공자 포인터를 사본으로 들지 않는다

        /** @brief 디스크에서 읽을 바이트 수입니다. */
        uint32 getStoredSize() const { return _listBlock.empty() ? 0 : _listBlock.back()._compressedEnd - _storedBegin; }
    };

    namespace
    {
        /** @brief 팩 헤더 바이트와 `PackEncryptionType` 를 오가는 정본입니다(`CompressionCodecTypeInfo` 와 같은 꼴). 읽은 바이트를 열거로 바로 캐스팅하지 않는다. */
        struct PackEncryptionTypeInfo
        {
            static constexpr uint8 toByte( PackEncryptionType type ) { return static_cast<uint8>( type ); }

            /** @brief @p value 가 열거자 하나면 @p outType 에 담고 true, 아니면 false 입니다. */
            [[nodiscard]] static constexpr bool tryFromByte( uint8 value, PackEncryptionType& outType )
            {
                const PackEncryptionType type = static_cast<PackEncryptionType>( value );
                switch ( type )
                {
                    case PackEncryptionType::None:
                    case PackEncryptionType::SimpleXor:
                    case PackEncryptionType::AES256GCM:
                    {
                        outType = type;
                        return true;
                    }
                }
                return false;
            }
        };

        struct PackReaderInternal
        {
            /**
             * @brief 항목 경로의 폴더(마지막 '/' 앞)입니다. '/' 가 없으면 팩 맨 위(빈 글)이고, 맨 앞 '/' 이거나 '/' 로 끝나는 경로(폴더 이름이 비거나 파일 이름이 빔)는
             *        어느 폴더의 항목도 아니라 nullopt 입니다.
             */
            static optional<string_view> findFolder( string_view path )
            {
                const size_t slash = path.rfind( '/' );
                if ( slash == string_view::npos )
                    return string_view{};
                const bool bHasFolderAndName = 0 < slash && slash + 1 < path.size();
                if ( bHasFolderAndName == false )
                    return nullopt;
                return path.substr( 0, slash );
            }
        };
    } // namespace

    /**
     * @brief 블록 요약을 셀 제공자 칸입니다. 리더와 그 리더가 찍은 읽기 계획(비동기 완료 포함)이 함께 든다.
     * @details 요약은 공유 잠금 안에서 세고, 제공자가 내려갈 때(`release`)는 독점 잠금으로 비운다. 그래서 내려감은 세는 중인 셈을 기다리고, 그 뒤의 완료는 빈 칸을 본다.
     *          잠금 순서는 `_vfsMutex` → `_fileMutex` → 이 잠금이고, 이 잠금 안에서는 제공자 함수만 부른다.
     */
    struct PackReader::DigestProviderSlot
    {
        mutable shared_mutex             _mutex;
        INetSecurityProvider* _pProvider SW_GUARDED_BY( _mutex );

        explicit DigestProviderSlot( INetSecurityProvider& provider )
            : _mutex{}
            , _pProvider{ &provider }
        {
        }

        void release()
        {
            ScopedLock<shared_mutex> lock{ _mutex };
            _pProvider = nullptr;
        }
    };
    PackReader::PackReader()
        : _fileMutex{}
        , _file{}
        , _packFilePath{}
        , _header{}
        , _compression{ CompressionCodecType::None }
        , _listEntry{}
        , _listBlock{}
        , _listFolderEntry{}
        , _mountDomain{}
        , _stringPoolBytes{}
        , _listBlockDigest{}
        , _pDigestSlot{}
    {
    }

    PackReader::~PackReader()
    {
        close();
    }

    PackReader::PackReader( PackReader&& other ) noexcept
        : _fileMutex{}
        , _file{}
        , _packFilePath{}
        , _header{}
        , _compression{ CompressionCodecType::None }
        , _listEntry{}
        , _listBlock{}
        , _listFolderEntry{}
        , _mountDomain{}
        , _stringPoolBytes{}
        , _listBlockDigest{}
        , _pDigestSlot{}
    {
        // 새 객체의 잠금도 잡는다 — 아직 아무도 보지 않지만, 그래야 넘겨받는 칸이 `_fileMutex` 아래라는 선언과 맞는다.
        ScopedLockPair<mutex> lock{ _fileMutex, other._fileMutex };
        takeFromLocked( other );
    }

    PackReader& PackReader::operator=( PackReader&& other ) noexcept
    {
        if ( this != &other )
        {
            ScopedLockPair<mutex> lock{ _fileMutex, other._fileMutex };
            closeLocked();
            takeFromLocked( other );
        }
        return *this;
    }

    void PackReader::takeFromLocked( PackReader& other )
    {
        _file            = std::move( other._file );
        _packFilePath    = std::move( other._packFilePath );
        _header          = other._header;
        _compression     = other._compression;
        _listEntry       = std::move( other._listEntry );
        _listBlock       = std::move( other._listBlock );
        _listFolderEntry = std::move( other._listFolderEntry );
        _mountDomain     = std::move( other._mountDomain );
        _stringPoolBytes = std::move( other._stringPoolBytes );
        _listBlockDigest = std::move( other._listBlockDigest );
        _pDigestSlot     = std::move( other._pDigestSlot );
        // 옮겨진 쪽의 헤더 사본 · 옮긴 벡터(유효하나 내용 불특정)가 옛 팩 값으로 남지 않게 닫힌 상태로 되돌린다.
        other.closeLocked();
    }

    bool PackReader::open( const IContentFileSource& source, const DiskPath& packFilePath, const PackIndexTrust* pTrust )
    {
        // 잠금은 잎이다 — 오류 · 안내 로그는 잠금을 놓은 뒤에 쓴다(실패 경로는 먼저 닫고 놓고, 콘텐츠 소스가 남기는 줄은 미룬다).
        const ScopedDeferredLog deferredLog;
        UniqueLock<mutex>       lock{ _fileMutex };
        closeLocked();

        if ( packFilePath.empty() )
            return false;

        const AsyncFileHandle file = source.open( packFilePath ); // DiskPath 는 이미 `/` 구분자다
        if ( file.isValid() == false )
        {
            lock.unlock();
            SW_LOG_ERROR_ID( "PackReader.FailedOpenPack", "Failed to open pack file: %#", packFilePath.str() );
            return false;
        }

        _file         = file;
        _packFilePath = packFilePath;

        // 1. 헤더(96B)를 읽는다 — 파일의 마지막 96 바이트다(`PackHeader.h` 머리말)
        const uint64 fileSize = _file.getSize();
        if ( fileSize < sizeof( PackHeader ) || _file.readAt( fileSize - sizeof( PackHeader ), &_header, sizeof( PackHeader ) ) == false )
        {
            closeLocked();
            lock.unlock();
            SW_LOG_ERROR_ID( "PackReader.CorruptedPackHeader", "Corrupted pack header: %#", packFilePath.str() );
            return false;
        }

        const expected<void> head = kPackFormat.check( _header._magic, _header._formatVersion );
        if ( head.has_value() == false )
        {
            closeLocked();
            lock.unlock();
            return FormatDesc::report( head, packFilePath.str() );
        }

        // 암호화한 팩은 받지 않는다. 풀 방법이 없으므로 플래그 · 방식을 보고 거절한다(평문으로 풀지 않는다).
        PackEncryptionType headerEncryption = PackEncryptionType::None;
        const bool         bPlain           = ( _header._flags & static_cast<uint16>( PackFlag::Encrypted ) ) == 0 &&
                                              PackEncryptionTypeInfo::tryFromByte( _header._encryptionType, headerEncryption ) && headerEncryption == PackEncryptionType::None;
        if ( bPlain == false )
        {
            const uint32 encryptionType = static_cast<uint32>( _header._encryptionType );
            closeLocked();
            lock.unlock();
            SW_LOG_ERROR_ID( "PackReader.EncryptedPacksNotSupported", "Encrypted packs are not supported (encryption type %#): %#", encryptionType, packFilePath.str() );
            return false;
        }
        // 모르는 압축 방식인 팩을 열어 두면 항목마다 읽을 때 진다. 여는 자리에서 한 번 거절한다(코덱이 등록됐는지는 읽을 때 본다 — 레지스트리 없이 여는 도구가 있다).
        CompressionCodecType headerCompression = CompressionCodecType::None;
        if ( CompressionCodecTypeInfo::tryFromByte( _header._compressionType, headerCompression ) == false )
        {
            const uint32 compressionType = static_cast<uint32>( _header._compressionType );
            closeLocked();
            lock.unlock();
            SW_LOG_ERROR_ID( "PackReader.UnknownCompressionType", "Pack has an unknown compression type %#: %#", compressionType, packFilePath.str() );
            return false;
        }
        _compression = headerCompression;

        // 2. FAT 인덱스와 스트링 풀을 읽는다
        if ( loadIndexTable( pTrust ) == false )
        {
            closeLocked();
            lock.unlock();
            SW_LOG_ERROR_ID( "PackReader.FailedLoadFATIndex", "Failed to load FAT index table from pack: %#", packFilePath.str() );
            return false;
        }

#if defined( SW_DO_CHECKS )
        const CompressionCodecType compression = headerCompression;
        const PackEncryptionType   encryption  = headerEncryption;
        const uint32               fileCount   = _header._fileCount;
#endif
        lock.unlock(); // 잠금은 잎이다 — 안내 로그는 놓은 뒤에 쓴다
#if defined( SW_DO_CHECKS )
        SW_LOG_INFO_ID( "PackReader.OpenedPackFilesCompression", "Opened pack %# (Files: %# | Compression: %# | Encryption: %#)", packFilePath.str(), fileCount,
                        EnumNameCache::getEnumName( compression ), EnumNameCache::getEnumName( encryption ) );
#endif

        return true;
    }

    bool PackReader::tryComputeDigest( INetSecurityProvider& provider, const uint8* pData, const uint64 size, PackDigest& outDigest )
    {
        if ( size > static_cast<uint64>( MathUtil::kMaxInt32 ) )
            return false;
        return provider.tryComputeSHA256( pData, static_cast<int32>( size ), outDigest._arrByte );
    }

    bool PackReader::tryComputeIndexDigest( INetSecurityProvider& provider, const uint8* pFileData, const uint64 fileSize, PackDigest& outDigest )
    {
        if ( pFileData == nullptr || fileSize < sizeof( PackHeader ) )
            return false;
        PackHeader header;
        Memory::copy( &header, pFileData + ( fileSize - sizeof( PackHeader ) ), sizeof( PackHeader ) );
        const bool bHasBlockHash = ( header._flags & static_cast<uint16>( PackFlag::HasBlockHash ) ) != 0;
        const bool bHeaderValid  = kPackFormat.check( header._magic, header._formatVersion ).has_value() && bHasBlockHash;
        if ( bHeaderValid == false || header._indexOffset > fileSize - sizeof( PackHeader ) )
            return false;
        return tryComputeDigest( provider, pFileData + header._indexOffset, fileSize - header._indexOffset, outDigest );
    }

    void PackReader::close()
    {
        // 읽기 함수들은 `_fileMutex` 를 쥐고 상태를 읽는다 — 닫기도 같은 잠금 아래에서 지운다(관리자의 내리기는 다른 스레드의 읽기와 겹친다).
        ScopedLock<mutex> lock{ _fileMutex };
        closeLocked();
    }

    void PackReader::closeLocked()
    {
        _file.close();
        _packFilePath = DiskPath{};
        _header       = PackHeader{};
        _compression  = CompressionCodecType::None;
        _listEntry.clear();
        _listBlock.clear();
        _listFolderEntry.clear();
        _mountDomain.clear();
        _stringPoolBytes.clear();
        _listBlockDigest.clear();
        _pDigestSlot.reset(); // 걸린 읽기의 계획은 제 사본을 들고 끝까지 간다
    }

    void PackReader::releaseDigestProvider()
    {
        ScopedLock<mutex> lock{ _fileMutex };
        if ( _pDigestSlot != nullptr )
            _pDigestSlot->release();
    }

    bool PackReader::isOpen() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _file.isValid();
    }

    optional<PackReader::EntryIndex> PackReader::findEntryIndex( uint64 pathHash ) const
    {
        // FAT 은 경로 해시 오름차순이고 같은 해시가 없다(열 때 확인했다) — 이진 탐색이다. 30 만 항목에 19 단계.
        const PackFileEntryOnDisk* pEntry = VectorUtil::findSortedBy<&PackFileEntryOnDisk::_pathHash>( _listEntry, pathHash );
        if ( pEntry == nullptr )
            return nullopt;
        return static_cast<EntryIndex>( pEntry - _listEntry.data() );
    }

    string_view PackReader::getEntryPath( EntryIndex entryIndex ) const
    {
        const string_view pool{ _stringPoolBytes.data(), _stringPoolBytes.size() };
        const uint32      offset = _listEntry[entryIndex]._stringPoolOffset;
        return pool.substr( offset, pool.find( '\0', offset ) - offset );
    }

    bool PackReader::hasFile( uint64 pathHash ) const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return findEntryIndex( pathHash ).has_value();
    }

    uint64 PackReader::makePathHash( string_view relativePath )
    {
        return Hash::compute( relativePath, TextCase::IgnoreCase );
    }

    bool PackReader::hasFile( string_view relativePath ) const
    {
        return hasFile( makePathHash( relativePath ) );
    }

    bool PackReader::tryGetFileEntry( uint64 pathHash, PackFileEntry& outEntry ) const
    {
        ScopedLock<mutex>          lock{ _fileMutex };
        const optional<EntryIndex> entryIndex = findEntryIndex( pathHash );
        if ( entryIndex.has_value() == false )
            return false;
        const PackFileEntryOnDisk& diskEntry = _listEntry[*entryIndex];
        outEntry._pathHash                   = diskEntry._pathHash;
        outEntry._dataOffset                 = diskEntry.getDataOffset();
        outEntry._storage                    = static_cast<PackEntryStorage>( diskEntry.getStorageValue() ); // 열 때 범위를 확인했다
        outEntry._compressedSize             = diskEntry._compressedSize;
        outEntry._uncompressedSize           = diskEntry._uncompressedSize;
        outEntry._firstBlock                 = diskEntry._firstBlock;
        outEntry._relativePath.assign( getEntryPath( *entryIndex ) );
        return true;
    }

    bool PackReader::tryGetFileEntry( string_view relativePath, PackFileEntry& outEntry ) const
    {
        return tryGetFileEntry( makePathHash( relativePath ), outEntry );
    }

    void PackReader::collectAllEntryPaths( vector<string>& outListPath ) const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        for ( EntryIndex entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            outListPath.emplace_back( getEntryPath( entryIndex ) );
        }
    }

    void PackReader::collectPathHashes( vector<uint64>& outListPathHash ) const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        for ( const PackFileEntryOnDisk& entry : _listEntry )
        {
            outListPathHash.push_back( entry._pathHash );
        }
    }

    void PackReader::collectFolderEntries( string_view folder, vector<string>& outListPath ) const
    {
        // 폴더 색인(`populateFolderIndex`)에서 그 폴더의 항목만 읽는다 — 팩 전체를 잠금 안에서 훑지 않는다. 경로 해시는 대소문자를 무시하므로 폴더 비교도 그렇다.
        const uint64      folderHash = makePathHash( folder );
        ScopedLock<mutex> lock{ _fileMutex };
        const auto        range = std::equal_range( _listFolderEntry.begin(), _listFolderEntry.end(), FolderEntry{ folderHash, 0 },
                                                    []( const FolderEntry& left, const FolderEntry& right )
        { return left._folderHash < right._folderHash; } );
        for ( auto it = range.first; it != range.second; ++it )
        {
            // 해시가 같은 다른 폴더(충돌)는 글로 거른다.
            const string_view           path      = getEntryPath( it->_entryIndex );
            const optional<string_view> entryRoot = PackReaderInternal::findFolder( path );
            if ( entryRoot.has_value() && StringUtil::equals( *entryRoot, folder, TextCase::IgnoreCase ) )
                outListPath.emplace_back( path );
        }
    }

    void PackReader::populateFolderIndex()
    {
        _listFolderEntry.clear();
        _listFolderEntry.reserve( _listEntry.size() );
        for ( EntryIndex entryIndex = 0; entryIndex < _listEntry.size(); ++entryIndex )
        {
            const optional<string_view> folder = PackReaderInternal::findFolder( getEntryPath( entryIndex ) );
            if ( folder.has_value() )
                _listFolderEntry.push_back( FolderEntry{ makePathHash( *folder ), entryIndex } );
        }
        VectorUtil::sort( _listFolderEntry, []( const FolderEntry& left, const FolderEntry& right )
        { return left._folderHash != right._folderHash ? left._folderHash < right._folderHash : left._entryIndex < right._entryIndex; } );
    }

    optional<uint64> PackReader::findFileSize( uint64 pathHash ) const
    {
        ScopedLock<mutex>          lock{ _fileMutex };
        const optional<EntryIndex> entryIndex = findEntryIndex( pathHash );
        if ( entryIndex.has_value() == false )
            return nullopt;
        return static_cast<uint64>( _listEntry[*entryIndex]._uncompressedSize );
    }

    ReadResult PackReader::makeReadPlan( uint64 pathHash, ByteRange range, PackReadPlan& outPlan, AsyncFileHandle& outFile ) const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        if ( _file.isValid() == false )
            return ReadResult::Missing;
        const optional<EntryIndex> entryIndex = findEntryIndex( pathHash );
        if ( entryIndex.has_value() == false )
            return ReadResult::Missing;

        const PackFileEntryOnDisk& entry  = _listEntry[*entryIndex];
        const uint64               offset = range._offset;
        uint64                     length = 0;
        if ( range.tryResolveSize( entry._uncompressedSize, length ) == false )
            return ReadResult::Invalid;

        // 걸친 블록 [first, last] 만 읽는다. 열 때 항목의 블록 줄이 표 안이고 누적 끝이 오르는 것을 확인했다.
        const uint32 blockSize    = _header._blockSize;
        const uint32 firstBlock   = static_cast<uint32>( offset / blockSize );
        const uint32 endBlock     = length == 0 ? firstBlock : static_cast<uint32>( ( offset + length - 1 ) / blockSize + 1 );
        const size_t tableBegin   = static_cast<size_t>( entry._firstBlock ) + firstBlock;
        outPlan._storedBegin      = firstBlock == 0 || length == 0 ? 0 : _listBlock[tableBegin - 1]._compressedEnd;
        outPlan._storedOffset     = entry.getDataOffset() + outPlan._storedBegin;
        outPlan._firstBlockIndex  = firstBlock;
        outPlan._uncompressedSize = entry._uncompressedSize;
        outPlan._blockSize        = blockSize;
        outPlan._sliceOffset      = static_cast<uint32>( offset - static_cast<uint64>( firstBlock ) * blockSize );
        outPlan._sliceSize        = static_cast<uint32>( length );
        // `Stored` 항목은 팩 코덱과 상관없이 블록의 저장 바이트가 원본이다 — 풀기 없이 복사만 한다.
        const bool bStored         = static_cast<PackEntryStorage>( entry.getStorageValue() ) == PackEntryStorage::Stored;
        outPlan._compression       = bStored ? CompressionCodecType::None : _compression;
        outPlan._bVerifyCRC        = ( _header._flags & static_cast<uint16>( PackFlag::HasCRC32 ) ) != 0;
        const ptrdiff_t tableFirst = static_cast<ptrdiff_t>( tableBegin );
        const ptrdiff_t tableEnd   = tableFirst + ( endBlock - firstBlock );
        outPlan._listBlock.assign( _listBlock.begin() + tableFirst, _listBlock.begin() + tableEnd );
        outPlan._pDigestSlot = _pDigestSlot;
        if ( _pDigestSlot != nullptr ) // 신뢰를 받아 열었으면 블록 해시 표가 있다(`loadIndexTable`)
            outPlan._listBlockDigest.assign( _listBlockDigest.begin() + tableFirst, _listBlockDigest.begin() + tableEnd );
        outFile = _file;
        return ReadResult::Read;
    }

    bool PackReader::decodeStoredBytes( const PackReadPlan& plan, string_view packPath, const vector<uint8>& storedBytes, vector<uint8>& outBytes )
    {
        outBytes.clear();
        // 블록 k(항목 안 번호 first + k)의 저장 바이트는 [끝(k-1), 끝(k)) 에서 계획의 시작(`_storedBegin`)을 뺀 자리다.
        shared_ptr<ICompressionCodec> pCodec;
        if ( plan._compression != CompressionCodecType::None )
        {
            pCodec = CompressionCodecRegistrySubsystem::findCodec( plan._compression );
            if ( pCodec == nullptr )
            {
                SW_LOG_ERROR_ID( "PackReader.UnsupportedCompressionTypePack", "Unsupported compression type %# in pack: %#", static_cast<uint32>( plan._compression ), packPath );
                return false;
            }
        }
        const auto getRawSize = [&plan]( size_t blockOrdinal ) -> size_t
        {
            const uint64 rawBegin = static_cast<uint64>( plan._firstBlockIndex + blockOrdinal ) * plan._blockSize;
            return static_cast<size_t>( plan._uncompressedSize - rawBegin < plan._blockSize ? plan._uncompressedSize - rawBegin : plan._blockSize );
        };
        // 원본 크기는 파일에서 온 값이다. 블록마다 저장 바이트로 나올 수 있는 크기인지 본 뒤에만 resize 한다(B-5).
        uint32 storedBegin = plan._storedBegin;
        size_t decodedSize = 0;
        for ( size_t ordinal = 0; ordinal < plan._listBlock.size(); ++ordinal )
        {
            const uint32 storedSize = plan._listBlock[ordinal]._compressedEnd - storedBegin;
            const size_t rawSize    = getRawSize( ordinal );
            const bool   bFits      = pCodec != nullptr ? rawSize <= pCodec->decompressBound( storedSize ) : rawSize == storedSize;
            if ( bFits == false )
            {
                SW_LOG_ERROR_ID( "PackReader.OriginalSizeEntryExceeds", "A block's original size does not fit its stored size in pack %# (%# from %# stored bytes)", packPath,
                                 static_cast<uint64>( rawSize ), storedSize );
                return false;
            }
            storedBegin = plan._listBlock[ordinal]._compressedEnd;
            decodedSize += rawSize;
        }
        if ( storedBytes.size() != storedBegin - plan._storedBegin )
            return false;

        // 통째 읽기는 결과 버퍼에 바로 풀고, 범위 읽기는 걸친 블록을 푼 뒤 그 범위만 남긴다.
        outBytes.resize( decodedSize );
        storedBegin = plan._storedBegin;
        for ( size_t ordinal = 0; ordinal < plan._listBlock.size(); ++ordinal )
        {
            const PackBlockEntryOnDisk& block      = plan._listBlock[ordinal];
            const uint8*                pStored    = storedBytes.data() + ( storedBegin - plan._storedBegin );
            const size_t                storedSize = block._compressedEnd - storedBegin;
            uint8*                      pRaw       = outBytes.data() + ordinal * plan._blockSize;
            const size_t                rawSize    = getRawSize( ordinal );
            storedBegin                            = block._compressedEnd;
            // 서명 채널이면 풀기 전에 저장 바이트의 요약을 견준다 — 바뀐 바이트가 코덱에 닿지 않는다.
            if ( plan._pDigestSlot != nullptr )
            {
                PackDigest actualDigest;
                bool       bRetired = false;
                bool       bHashed  = false;
                {
                    const DigestProviderSlot&      slot = *plan._pDigestSlot;
                    ScopedSharedLock<shared_mutex> providerLock{ slot._mutex };
                    bRetired = slot._pProvider == nullptr;
                    bHashed  = bRetired == false && slot._pProvider->tryComputeSHA256( pStored, static_cast<int32>( storedSize ), actualDigest._arrByte );
                }
                if ( bRetired )
                {
                    SW_LOG_ERROR_ID( "PackReader.DigestProviderRetired", "A block of a signed pack cannot be checked - the crypto provider is gone: %#", packPath );
                    outBytes.clear();
                    return false;
                }
                if ( bHashed == false || actualDigest != plan._listBlockDigest[ordinal] )
                {
                    SW_LOG_ERROR_ID( "PackReader.BlockDigestMismatch", "Block %# of a signed pack does not match its digest - the pack was changed after signing: %#",
                                     static_cast<uint64>( plan._firstBlockIndex + ordinal ), packPath );
                    outBytes.clear();
                    return false;
                }
            }
            size_t decoded{ rawSize };
            if ( pCodec == nullptr )
            {
                Memory::copy( pRaw, pStored, rawSize );
            }
            else if ( pCodec->decompress( pStored, storedSize, pRaw, rawSize, decoded ) == false || decoded != rawSize )
            {
                SW_LOG_ERROR_ID( "PackReader.DecompressionFailedEntryPack", "Decompression failed for block %# of an entry in pack: %#", static_cast<uint64>( plan._firstBlockIndex + ordinal ), packPath );
                outBytes.clear();
                return false;
            }
            // CRC32 로 블록마다 검증한다. 플래그가 있으면 늘 대조한다 — 저장된 값이 0 일 때 건너뛰면 그 칸을 0 으로 지우는 것만으로 검사가 꺼진다.
            const uint32 expectedCRC = block._crc32; // 묶음(pack 1) 칸은 참조로 넘기지 않는다
            const uint32 computedCRC = plan._bVerifyCRC ? Hash::compute<HashAlgorithm::CRC32>( pRaw, rawSize ) : expectedCRC;
            if ( computedCRC != expectedCRC )
            {
                SW_LOG_ERROR_ID( "PackReader.CRC32ChecksumMismatchPack", "CRC32 checksum mismatch in block %# of pack %# (computed 0x%08x vs expected 0x%08x)",
                                 static_cast<uint64>( plan._firstBlockIndex + ordinal ), packPath, computedCRC,
                                 expectedCRC );
                outBytes.clear();
                return false;
            }
        }
        if ( plan._sliceOffset != 0 || plan._sliceSize != outBytes.size() )
        {
            // 빈 조각은 옮기지 않는다 — 빈 버퍼의 data() 는 nullptr 일 수 있어 오프셋을 더하면 UB 다(UBSan, Linux sanitize).
            if ( plan._sliceSize != 0 )
                Memory::move( outBytes.data(), outBytes.data() + plan._sliceOffset, plan._sliceSize );
            outBytes.resize( plan._sliceSize );
        }
        return true;
    }

    bool PackReader::readFile( uint64 pathHash, ByteRange range, vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        PackReadPlan     plan{};
        AsyncFileHandle  file;
        const ReadResult planned = makeReadPlan( pathHash, range, plan, file );
        if ( planned == ReadResult::Invalid )
            SW_LOG_ERROR_ID( "PackReader.RangeOutsideEntry", "Pack range read [%#, +%#) lies outside the entry with path hash %#", range._offset, range._size, pathHash );
        if ( planned != ReadResult::Read )
            return false;

        // 읽기는 잠금 밖이다 — 위치 지정 읽기라 다른 스레드의 읽기와 겹쳐도 된다.
        vector<uint8> storedBytes;
        storedBytes.resize( plan.getStoredSize() );
        if ( file.readAt( plan._storedOffset, storedBytes.data(), storedBytes.size() ) == false )
        {
            SW_LOG_ERROR_ID( "PackReader.ReadErrorPackBytes", "Read error in pack %# (%# bytes at offset %#)", file.getPath(), storedBytes.size(), plan._storedOffset );
            return false;
        }
        return decodeStoredBytes( plan, file.getPath(), storedBytes, outBytes );
    }

    bool PackReader::readFile( string_view relativePath, ByteRange range, vector<uint8>& outBytes ) const
    {
        return readFile( makePathHash( relativePath ), range, outBytes );
    }

    bool PackReader::readTextFile( string_view relativePath, string& outText ) const
    {
        vector<uint8> bytes;
        if ( readFile( relativePath, ByteRange::whole(), bytes ) == false )
            return false;

        StringUtil::assignTextWithoutBom( outText, bytes );
        return true;
    }

    AsyncReadHandle PackReader::readAsync( AsyncFileIOSubsystem& io, uint64 pathHash, ByteRange range, Priority priority, const AssetReadCompleteDelegate& onComplete ) const
    {
        PackReadPlan     plan{};
        AsyncFileHandle  file;
        const ReadResult planned = makeReadPlan( pathHash, range, plan, file );
        if ( planned == ReadResult::Invalid )
            SW_LOG_ERROR_ID( "PackReader.RangeOutsideEntry", "Pack range read [%#, +%#) lies outside the entry with path hash %#", range._offset, range._size, pathHash );
        if ( planned != ReadResult::Read )
            return AsyncReadHandle{};

        // 완료는 리더가 아니라 계획 · 파일 핸들 사본을 든다 — 그 사이 팩을 내려도 끝까지 읽고 푼다. 셋(받은 완료 델리게이트 포함)은 델리게이트 인라인 버퍼를
        // 넘어 요청과 같이 사는 공유 칸 하나에 둔다(요청마다 한 번, 요청이 이미 할당한다).
        struct Completion
        {
            PackReadPlan              _plan;
            AsyncFileHandle           _file;
            AssetReadCompleteDelegate _onComplete;
        };
        const shared_ptr<const Completion> pCompletion = make_shared<const Completion>( Completion{ plan, file, onComplete } );
        return io.read( file, ByteRange{ plan._storedOffset, plan.getStoredSize() }, priority, SW_DELEGATE_LAMBDA( AsyncReadCompleteDelegate, [pCompletion]( AsyncReadResult& result )
        {
            const Completion& completion = *pCompletion;
            vector<uint8>     bytes;
            bool              bSuccess = false;
            if ( result.hasSucceeded() )
                bSuccess = decodeStoredBytes( completion._plan, completion._file.getPath(), result._bytes, bytes );
            else if ( result._status != AsyncIOStatus::Canceled )
                SW_LOG_ERROR_ID( "PackReader.ReadErrorPackOffset", "Read error in pack %# (%# at offset %#)", completion._file.getPath(), EnumNameCache::getEnumName( result._status ), completion._plan._storedOffset );
            if ( completion._onComplete.isBound() )
                completion._onComplete( bSuccess, bytes );
        } ) );
    }

    PackHeader PackReader::getHeader() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _header;
    }

    uint32 PackReader::getDLCAppID() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _header._dlcAppID;
    }

    uint32 PackReader::getFileCount() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _header._fileCount;
    }

    DiskPath PackReader::getPackPath() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _packFilePath;
    }

    bool PackReader::isPackPath( const DiskPath& packFilePath ) const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _packFilePath.isSamePath( packFilePath );
    }

    string PackReader::getMountDomain() const
    {
        ScopedLock<mutex> lock{ _fileMutex };
        return _mountDomain;
    }

    bool PackReader::loadIndexTable( const PackIndexTrust* pTrust )
    {
        // 항목이 없는 팩도 풀(마운트 도메인)은 읽는다.
        if ( _file.isValid() == false )
            return true;

        const uint64 fileSize = _file.getSize();
        if ( validateHeaderGeometry( fileSize ) == false )
            return false;

        // 항목 경로 목록(스트링 풀)은 필수다 — 폴더 나열(`collectFolderEntries`)이 이것 말고는 항목 이름을 알 길이 없다. 해시만 든 팩을
        // 받아 주면 그 팩의 폴더는 조용히 비어 보인다.
        const bool bHasStringPool = ( _header._flags & static_cast<uint16>( PackFlag::HasStringPool ) ) != 0;
        if ( bHasStringPool == false || _header._stringPoolSize == 0 )
        {
            SW_LOG_ERROR_ID( "PackReader.PackNoEntryPath", "Pack has no entry path list (string pool) - cook it again with App --cook-packs: %#", _packFilePath.str() );
            return false;
        }

        // 색인 구역(FAT · 블록 표 · 블록 해시 표 · 스트링 풀 · 헤더)은 `_indexOffset` 부터 파일 끝까지 빈틈 없는 한 구간이다(`validateHeaderGeometry`).
        // 한 번 읽어 요약을 견주고 그 바이트에서 색인을 꺼낸다 — 검증한 바이트가 곧 쓰는 바이트다(확인과 사용 사이의 틈이 없다).
        vector<uint8> listIndexByte;
        listIndexByte.resize( static_cast<size_t>( fileSize - _header._indexOffset ) );
        if ( _file.readAt( _header._indexOffset, listIndexByte.data(), listIndexByte.size() ) == false )
        {
            SW_LOG_ERROR_ID( "PackReader.FailedReadFATIndex", "Failed to read FAT index table from pack: %#", _packFilePath.str() );
            return false;
        }
        const bool bHasBlockHash = ( _header._flags & static_cast<uint16>( PackFlag::HasBlockHash ) ) != 0;
        if ( pTrust != nullptr )
        {
            PackDigest actualDigest;
            const bool bHashed = tryComputeDigest( pTrust->getProvider(), listIndexByte.data(), listIndexByte.size(), actualDigest );
            if ( bHashed == false || actualDigest != pTrust->getIndexDigest() )
            {
                SW_LOG_ERROR_ID( "PackReader.IndexDigestMismatch", "Pack index does not match its signed digest - the pack was changed after signing: %#", _packFilePath.str() );
                return false;
            }
            // 헤더는 요약보다 먼저 따로 읽었다 — 요약한 바이트의 헤더와 같아야 그 헤더를 믿는다.
            if ( Memory::compare( listIndexByte.data() + listIndexByte.size() - sizeof( PackHeader ), &_header, sizeof( PackHeader ) ) != 0 )
            {
                SW_LOG_ERROR_ID( "PackReader.IndexChangedWhileOpening", "Pack header changed while the pack was opened: %#", _packFilePath.str() );
                return false;
            }
            // 서명 채널의 팩은 블록마다 요약을 든다 — 없으면 색인만 믿고 페이로드는 CRC(손상 검사)로만 보게 된다.
            if ( bHasBlockHash == false )
            {
                SW_LOG_ERROR_ID( "PackReader.TrustedPackWithoutBlockHashes", "Signed pack has no block hash table - make the patch again with a signer: %#", _packFilePath.str() );
                return false;
            }
            _pDigestSlot = sw::make_shared<DigestProviderSlot>( pTrust->getProvider() );
        }
        // 잠금을 쥔 이 함수에서 값을 떠 넘긴다 — 람다 본문은 쥔 잠금을 물려받지 않는다(스레드 안전성 분석).
        const uint64 indexOffset   = _header._indexOffset;
        const auto   copyIndexPart = [indexOffset, &listIndexByte]( uint64 offset, void* pDestination, size_t size )
        {
            if ( size > 0 )
                Memory::copy( pDestination, listIndexByte.data() + ( offset - indexOffset ), size );
        };
        vector<PackFileEntryOnDisk> listDiskEntry( _header._fileCount );
        _listBlock.resize( _header._blockCount );
        _listBlockDigest.resize( pTrust != nullptr ? _header._blockCount : 0 ); // 신뢰 없이 연 팩은 블록 요약을 견주지 않으므로 표를 들지 않는다
        _stringPoolBytes.resize( static_cast<size_t>( _header._stringPoolSize ) );
        copyIndexPart( _header._indexOffset, listDiskEntry.data(), listDiskEntry.size() * sizeof( PackFileEntryOnDisk ) );
        copyIndexPart( _header._blockTableOffset, _listBlock.data(), _listBlock.size() * sizeof( PackBlockEntryOnDisk ) );
        copyIndexPart( _header._blockHashOffset, _listBlockDigest.data(), _listBlockDigest.size() * sizeof( PackDigest ) );
        copyIndexPart( _header._stringPoolOffset, _stringPoolBytes.data(), _stringPoolBytes.size() );

        const string_view pool{ _stringPoolBytes.data(), _stringPoolBytes.size() };
        const size_t      domainEnd = pool.find( '\0' );
        if ( domainEnd == string_view::npos )
        {
            SW_LOG_ERROR_ID( "PackReader.PackNoMountDomain", "Pack has no mount domain at the start of its string pool: %#", _packFilePath.str() );
            return false;
        }
        _mountDomain.assign( pool.substr( 0, domainEnd ) );
        // 소유 확인(`PackManager`)과 패치 빼기(`PackPatchBuilder`)는 AppID 로 DLC 를 가린다. AppID 가 빠진 DLC 팩을 열어 주면 사지 않은 플레이어에게도 붙으므로 도메인과 맞지 않는 팩은 열지 않는다.
        if ( AssetPaths::isDLCPack( _mountDomain ) != ( _header._dlcAppID != 0 ) )
        {
            SW_LOG_ERROR_ID( "PackReader.DLCAppIDMismatch", "팩 '%#' 의 DLC AppID %# 이 마운트 도메인 '%#' 과 맞지 않는다 - DLC 팩(dlc/<이름>)은 AppID 가 꼭 있고 다른 팩은 없다(다시 굽는다)", _packFilePath.str(),
                             static_cast<uint32>( _header._dlcAppID ), _mountDomain );
            return false;
        }

        // FAT 은 경로 해시 오름차순이어야 한다 — 리더는 정렬을 믿고 이진 탐색한다. 같은 해시 둘도 거절한다(어느 쪽이 이길지 조용히 정하지 않는다).
        // 항목 검사보다 먼저 FAT 전체를 본다 — 순서가 바뀐 FAT 은 블록 줄도 어긋나므로, 뒤에서 보면 원인 대신 블록 불일치로 보고된다.
        for ( size_t entryIndex = 1; entryIndex < listDiskEntry.size(); ++entryIndex )
        {
            if ( listDiskEntry[entryIndex]._pathHash <= listDiskEntry[entryIndex - 1]._pathHash )
            {
                SW_LOG_ERROR_ID( "PackReader.UnsortedIndex", "Pack index is not in ascending path hash order (entry %#) - cook it again: %#", static_cast<uint64>( entryIndex ), _packFilePath.str() );
                return false;
            }
        }
        uint32 expectedFirstBlock = 0;
        for ( const PackFileEntryOnDisk& diskEntry : listDiskEntry )
        {
            // 항목도 페이로드 구역 안을 가리켜야 하고 블록 줄이 맞아야 한다. `readFile` 은 항목 · 블록이 적어 둔 크기를 그대로 `resize` 에 넣는다 —
            // 손상된 32바이트 항목 하나가 4GB 할당 요청이 된다. 여기서 한 번 걸러 두면 `readFile` 은 그 값을 믿어도 된다.
            if ( validateFileEntry( diskEntry, _header._totalDataSize, expectedFirstBlock ) == false )
                return false;
            expectedFirstBlock += static_cast<uint32>( ( static_cast<uint64>( diskEntry._uncompressedSize ) + _header._blockSize - 1 ) / _header._blockSize );

            // 풀 안에서만 읽는다. `const utf8*` 를 그대로 넘기면 string 이 NUL 을 찾아 풀 밖까지 훑는다. 종결자가 풀 안에 없거나
            // (끊긴 다운로드 · 손상) 경로의 해시가 항목과 다르면 이 팩의 나열이 읽을 수 없는 이름을 내놓으므로 팩을 거절한다.
            const size_t terminator = diskEntry._stringPoolOffset < pool.size() ? pool.find( '\0', diskEntry._stringPoolOffset ) : string_view::npos;
            if ( terminator == string_view::npos || terminator == diskEntry._stringPoolOffset )
            {
                SW_LOG_ERROR_ID( "PackReader.PackEntryPathLies", "Pack entry path lies outside the string pool or is empty (offset %#): %#", static_cast<uint32>( diskEntry._stringPoolOffset ), _packFilePath.str() );
                return false;
            }
            const string_view path = pool.substr( diskEntry._stringPoolOffset, terminator - diskEntry._stringPoolOffset );
            if ( makePathHash( path ) != diskEntry._pathHash )
            {
                SW_LOG_ERROR_ID( "PackReader.PackEntryPathDoes", "Pack entry path '%#' does not match its path hash: %#", path, _packFilePath.str() );
                return false;
            }
        }
        // 블록 표는 항목들의 블록을 FAT 순서로 빈틈 없이 잇는다 — 남는 줄이 있으면 쓰는 쪽과 읽는 쪽이 형식을 다르게 본다.
        if ( expectedFirstBlock != _header._blockCount )
        {
            SW_LOG_ERROR_ID( "PackReader.PackBlockTableDisagrees", "Pack block table has %# blocks but its entries use %#: %#", static_cast<uint32>( _header._blockCount ), expectedFirstBlock, _packFilePath.str() );
            return false;
        }

        _listEntry = std::move( listDiskEntry );
        populateFolderIndex();
        return true;
    }

    bool PackReader::validateHeaderGeometry( uint64 fileSize ) const
    {
        // 헤더가 인덱스 크기를 두 번 말한다. `_indexSize` 로 한 번, `_fileCount` 로 한 번.
        // 둘이 어긋난 팩은 리더와 쿠커가 레이아웃을 다르게 보고 있다는 뜻이므로 여기서 멈춘다.
        const uint64 derivedIndexSize = static_cast<uint64>( _header._fileCount ) * sizeof( PackFileEntryOnDisk );
        if ( _header._indexSize != derivedIndexSize )
        {
            SW_LOG_ERROR_ID( "PackReader.PackIndexSizeDisagrees", "Pack index size disagrees with file count in %# (header says %#, %# entries need %#)",
                             _packFilePath.str(), static_cast<uint64>( _header._indexSize ), static_cast<uint32>( _header._fileCount ), derivedIndexSize );
            return false;
        }

        if ( PackHeader::isBlockSizeValid( _header._blockSize ) == false )
        {
            SW_LOG_ERROR_ID( "PackReader.PackBlockSizeInvalid", "Pack block size %# is not a power of two within the format limits: %#", static_cast<uint32>( _header._blockSize ), _packFilePath.str() );
            return false;
        }

        // 그리고 그 구역들이 헤더 앞(파일 안)에 있어야 한다. 헤더의 수를 그대로 믿고 `resize` 하면 잘린 팩 하나가 수십 기가짜리 할당 요청이 될 수 있다.
        // 뺄셈으로 측정한다. `offset + size` 는 넘칠 수 있다.
        const uint64 headerOffset = fileSize - sizeof( PackHeader ); // `open` 이 파일이 헤더보다 큰 것을 확인했다
        const auto   isOutside    = [headerOffset]( uint64 offset, uint64 size )
        { return offset > headerOffset || size > headerOffset - offset; };
        if ( isOutside( _header._indexOffset, derivedIndexSize ) )
        {
            SW_LOG_ERROR_ID( "PackReader.PackIndexTableLies", "Pack index table lies outside the file %# (offset %#, size %#, file %#)",
                             _packFilePath.str(), static_cast<uint64>( _header._indexOffset ), derivedIndexSize, fileSize );
            return false;
        }
        const uint64 blockTableSize = static_cast<uint64>( _header._blockCount ) * sizeof( PackBlockEntryOnDisk );
        if ( isOutside( _header._blockTableOffset, blockTableSize ) )
        {
            SW_LOG_ERROR_ID( "PackReader.PackBlockTableLies", "Pack block table lies outside the file %# (offset %#, size %#, file %#)",
                             _packFilePath.str(), static_cast<uint64>( _header._blockTableOffset ), blockTableSize, fileSize );
            return false;
        }
        if ( isOutside( _header._stringPoolOffset, _header._stringPoolSize ) )
        {
            SW_LOG_ERROR_ID( "PackReader.PackStringPoolLies", "Pack string pool lies outside the file %# (offset %#, size %#, file %#)",
                             _packFilePath.str(), static_cast<uint64>( _header._stringPoolOffset ), static_cast<uint64>( _header._stringPoolSize ), fileSize );
            return false;
        }
        // 색인 구역은 FAT · 블록 표 · (블록 해시 표) · 스트링 풀 · 헤더가 빈틈 없이 잇는다 — 서명이 거는 구간이 정확히 이 구조들이고, 한 번에 읽는 크기가 색인에 묶인다.
        const bool   bHasBlockHash  = ( _header._flags & static_cast<uint16>( PackFlag::HasBlockHash ) ) != 0;
        const uint64 blockTableEnd  = _header._indexOffset + derivedIndexSize + blockTableSize;
        const uint64 blockHashSize  = bHasBlockHash ? static_cast<uint64>( _header._blockCount ) * sizeof( PackDigest ) : 0;
        const bool   bBlockHashFits = bHasBlockHash ? _header._blockHashOffset == blockTableEnd : _header._blockHashOffset == 0;
        const bool   bContiguous    = _header._blockTableOffset == _header._indexOffset + derivedIndexSize && bBlockHashFits &&
                                      _header._stringPoolOffset == blockTableEnd + blockHashSize && _header._stringPoolOffset + _header._stringPoolSize == headerOffset;
        if ( bContiguous == false )
        {
            SW_LOG_ERROR_ID( "PackReader.IndexNotContiguous", "Pack index sections do not follow each other up to the header: %#", _packFilePath.str() );
            return false;
        }
        // 쓰는 쪽이 적는 칸은 읽는 쪽도 본다. 섹터 경계가 다르면 배치 규칙이 다른 쓰기의 팩이고, 페이로드 구역 끝(항목이 가리킬 수 있는 끝)은 색인 앞이어야 한다.
        if ( _header._sectorAlignment != kPackSectorAlignment || _header._totalDataSize > _header._indexOffset )
        {
            SW_LOG_ERROR_ID( "PackReader.PayloadRegionInvalid", "Pack sector alignment %# or payload size %# does not fit the index at %#: %#", static_cast<uint32>( _header._sectorAlignment ),
                             static_cast<uint64>( _header._totalDataSize ), static_cast<uint64>( _header._indexOffset ), _packFilePath.str() );
            return false;
        }
        return true;
    }

    bool PackReader::validateFileEntry( const PackFileEntryOnDisk& diskEntry, uint64 payloadEnd, uint32 expectedFirstBlock ) const
    {
        // 페이로드가 페이로드 구역(FAT 앞) 안에 있어야 한다. 뺄셈으로 측정한다. `offset + size` 는 넘칠 수 있다.
        // 저장 방식은 디스크 값이다 — 모르는 값을 어느 방식으로도 읽지 않는다.
        if ( diskEntry.getStorageValue() >= kPackEntryStorageCount )
        {
            SW_LOG_ERROR_ID( "PackReader.UnknownEntryStorage", "Pack entry has an unknown storage method %#: %#", static_cast<uint32>( diskEntry.getStorageValue() ), _packFilePath.str() );
            return false;
        }
        const uint64 dataOffset = diskEntry.getDataOffset();
        if ( dataOffset > payloadEnd || diskEntry._compressedSize > payloadEnd - dataOffset )
        {
            SW_LOG_ERROR_ID( "PackReader.PackEntryPayloadLies", "Pack entry payload lies outside the payload region %# (offset %#, size %#, region end %#)",
                             _packFilePath.str(), dataOffset, diskEntry._compressedSize, payloadEnd );
            return false;
        }

        // 원본 크기는 파일 크기로 묶이지 않는다(그것이 압축의 요점이다). 상한은 `CompressionStream` 이 같은 이유로 이미 정해 둔 것을 쓴다.
        // "이 컨테이너가 다루는 가장 큰 조각" 의 답이 두 개일 이유가 없다.
        if ( static_cast<uint64>( diskEntry._uncompressedSize ) > CompressionStream::kMaxUncompressedSize )
        {
            SW_LOG_ERROR_ID( "PackReader.PackEntryClaimsUncompressed", "Pack entry claims an uncompressed size of %# bytes in %# — beyond what this container carries.",
                             diskEntry._uncompressedSize, _packFilePath.str() );
            return false;
        }

        // 블록 줄은 앞 항목의 줄에 바로 이어지고, 누적 끝은 0 이 아닌 크기로 오르며 마지막이 항목의 저장 크기다(블록 i 의 자리를 그대로 믿는다).
        const uint64 blockCount = ( static_cast<uint64>( diskEntry._uncompressedSize ) + _header._blockSize - 1 ) / _header._blockSize;
        bool         bBlocksFit = diskEntry._firstBlock == expectedFirstBlock && expectedFirstBlock <= _listBlock.size() && blockCount <= _listBlock.size() - expectedFirstBlock;
        uint32       storedEnd  = 0;
        for ( uint64 index = 0; bBlocksFit && index < blockCount; ++index )
        {
            const uint32 blockEnd = _listBlock[static_cast<size_t>( expectedFirstBlock + index )]._compressedEnd;
            bBlocksFit            = blockEnd > storedEnd;
            storedEnd             = blockEnd;
        }
        if ( bBlocksFit == false || storedEnd != diskEntry._compressedSize )
        {
            SW_LOG_ERROR_ID( "PackReader.PackEntryBlocksDisagree", "Pack entry blocks do not match the entry (first block %#, stored size %#): %#", static_cast<uint32>( diskEntry._firstBlock ),
                             static_cast<uint32>( diskEntry._compressedSize ), _packFilePath.str() );
            return false;
        }
        return true;
    }
} // namespace sw
