#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/Pack/PackHeader.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IContentFileSource;
    class INetSecurityProvider;

    /**
     * @class PackIndexTrust
     * @brief 서명 채널의 팩을 열 때 믿을 색인 요약입니다. 서명을 확인한 패치 목록의 `indexSHA256` 과 SHA-256 제공자를 든다(`PackPatchManifest::verify` 가 만든다).
     * @details 리더는 여는 핸들로 읽은 색인 구역의 요약이 이것과 같을 때만 열고, 읽을 때마다 블록 요약을 견준다. 제공자가 내려가기 전에 `PackManager` 가 리더의 칸을 비운다(`releaseDigestProvider`).
     */
    class PackIndexTrust
    {
    public:
        /** @brief 제공자는 참조로 받는다. 제공자 없는 신뢰는 만들 수 없고, "신뢰 없음" 은 `const PackIndexTrust*` 의 nullptr 하나다. */
        PackIndexTrust( INetSecurityProvider& provider, const PackDigest& indexDigest )
            : _pProvider{ &provider }
            , _indexDigest{ indexDigest }
        {
        }

        INetSecurityProvider& getProvider() const { return *_pProvider; }
        const PackDigest&     getIndexDigest() const { return _indexDigest; }

    private:
        INetSecurityProvider* _pProvider; ///< null 이 아니다. 참조 대신 포인터인 까닭은 대입(`vector` 칸)뿐이다
        PackDigest            _indexDigest;
    };

    /**
     * @class PackReader
     * @brief .pack(SWPK) 바이너리 아카이브 하나를 열고 64비트 경로 해시로 항목을 읽는 VFS 리더입니다.
     * @details 파일은 `AsyncFileHandle`(위치 지정 읽기)로 엽니다. 공유 파일 위치가 없어 여러 스레드의 `readFile` 이 잠금 없이 동시에 읽고,
     *          잠금은 색인을 찾는 동안만 쥡니다(압축 해제 · CRC 는 잠금 밖). 같은 핸들로 `readAsync` 가 비동기 IO 에 구간 읽기를 겁니다.
     *          색인은 디스크 그대로다. FAT(경로 해시 오름차순 — 아니면 열지 않는다)을 정렬 배열로 들고 이진 탐색하며, 경로는 스트링 풀을 가리키고
     *          폴더 나열은 (폴더 해시, 항목 번호) 정렬 배열이다. 예전에는 항목마다 경로 사본을 지은 해시 맵 둘을 들었다(감사 A-12) — 항목당 48 B + 풀이다.
     *          구간 읽기(`readFile` 의 `ByteRange`)는 걸친 블록만 읽어 푼다(밉 범위 읽기 R-6 의 자리).
     */
    REFLECT( DevReflect )
    class SW_API PackReader
    {
    public:
        REFLECT_BODY( DevReflect );
        PackReader();
        ~PackReader();

        PackReader( const PackReader& )            = delete;
        PackReader& operator=( const PackReader& ) = delete;

        PackReader( PackReader&& other ) noexcept;
        PackReader& operator=( PackReader&& other ) noexcept;

        /**
         * @brief .pack 파일을 열고 헤더와 FAT · 블록 표 · 스트링 풀을 메모리에 로드합니다.
         * @param source 파일을 여는 콘텐츠 소스. 여는 동안만 쓴다
         * @param packFilePath .pack 파일의 실제 경로
         * @param pTrust 서명 채널이면 믿을 색인 요약. 있으면 색인 구역의 SHA-256 이 같고 블록 해시 표가 있을 때만 열고, 읽을 때 블록 요약을 견준다
         * @return 유효한 SWPK 아카이브이고 인덱스를 읽었으면 true 입니다. FAT 이 경로 해시 오름차순이 아니면(같은 해시 둘 포함) 거절합니다.
         *         DLC 팩(`AssetPaths::isDLCPack`)인데 헤더에 AppID 가 없거나, DLC 팩이 아닌데 있어도 거절합니다.
         */
        [[nodiscard]] bool open( const IContentFileSource& source, const DiskPath& packFilePath, const PackIndexTrust* pTrust = nullptr );

        /**
         * @brief @p pData(@p size 바이트)의 SHA-256 을 @p outDigest 에 담습니다. 색인 요약 · 청크 목록의 팩 요약이 같은 셈을 쓴다.
         * @return 제공자 한 번 부르기의 크기 상한(int32)을 넘거나 제공자가 지면 false 입니다. 잘라 세지 않는다.
         */
        [[nodiscard]] static bool tryComputeDigest( INetSecurityProvider& provider, const uint8* pData, uint64 size, PackDigest& outDigest );
        /**
         * @brief 팩 파일 바이트 전체(@p pFileData, @p fileSize)에서 색인 구역(`_indexOffset` 부터 헤더를 포함한 파일 끝)의 SHA-256 을 @p outDigest 에 담습니다.
         * @details 서명 채널의 리더가 여는 핸들로 견주는 구간과 같다(`open` 의 @p pTrust). 청크 목록이 이 값을 들어 서명 채널이 청크를 연다(`PackManager::mountChunkPack`).
         * @return 헤더가 SWPK 가 아니거나, 블록 해시 표가 없거나(신뢰로 열 수 없는 팩), 색인 시작이 파일 밖이거나, 요약을 세지 못하면 false 입니다.
         */
        [[nodiscard]] static bool tryComputeIndexDigest( INetSecurityProvider& provider, const uint8* pFileData, uint64 fileSize, PackDigest& outDigest );
        /**
         * @brief 팩 항목 경로(구분자 '/')의 해시입니다(대소문자 무시). FAT · 폴더 색인 · 마운트 조회 · 쓰기가 모두 이것으로 센다.
         * @details 구분자가 섞였을 수 있는 쿠커 입력은 `PackStreamWriter::makePathHash` 가 접은 뒤 이것을 부른다.
         */
        [[nodiscard]] static uint64 makePathHash( string_view relativePath );

        /**
         * @brief 열려 있는 팩 파일을 닫고 인덱스 메모리를 해제합니다. 진행 중인 읽기는 제 파일 핸들 사본으로 끝까지 읽습니다.
         */
        void close();
        /**
         * @brief 블록 요약을 셀 제공자를 놓습니다(제공자가 내려간다). 신뢰를 받아 연 팩이면 그 뒤의 읽기는 오류로 집니다(요약을 견주지 않고는 읽지 않는다).
         * @details 이미 걸린 비동기 읽기도 같은 칸을 보므로 놓은 뒤에는 제공자를 부르지 않는다. 요약을 세는 중인 읽기가 있으면 그 셈이 끝날 때까지 기다린다.
         */
        void releaseDigestProvider();

        /** @brief 64비트 경로 해시로 파일이 있는지 확인합니다(이진 탐색). */
        bool hasFile( uint64 pathHash ) const;
        /** @brief 항목 @p pathHash 의 원본 크기입니다(없으면 nullopt) — 범위 읽기가 머리를 풀 때 파일 길이로 쓴다(`TextureMipLayout::parse`, MR-3). */
        [[nodiscard]] optional<uint64> findFileSize( uint64 pathHash ) const;

        /** @brief 가상 상대 경로로 파일이 있는지 확인합니다. */
        bool hasFile( string_view relativePath ) const;

        /** @brief 파일 항목의 메타데이터를 찾습니다(경로는 스트링 풀에서 복사한다). */
        bool tryGetFileEntry( uint64 pathHash, PackFileEntry& outEntry ) const;
        bool tryGetFileEntry( string_view relativePath, PackFileEntry& outEntry ) const;

        /**
         * @brief @p folder 바로 아래 항목(하위 폴더 안은 빼고)의 팩 안 경로를 @p outListPath 뒤에 덧붙입니다. 폴더 비교는 대소문자를 가리지 않습니다.
         * @param folder 팩 안 폴더(구분자 '/', 끝 '/' 없음). 빈 값이면 팩 맨 위 항목입니다.
         * @details 항목 경로 목록(스트링 풀)은 `open` 이 필수로 읽고 해시와 맞춰 두었으므로 나열은 실패하지 않습니다. 순서는 정하지 않습니다.
         */
        void collectFolderEntries( string_view folder, vector<string>& outListPath ) const;

        /** @brief 팩에 든 모든 항목의 팩 안 경로(하위 폴더 포함)를 @p outListPath 뒤에 덧붙입니다. 순서는 정하지 않습니다(패치 목록 셈이 정렬한다). */
        void collectAllEntryPaths( vector<string>& outListPath ) const;

        /** @brief 팩에 든 모든 항목의 경로 해시를 오름차순으로 @p outListPathHash 뒤에 덧붙입니다(FAT 순서 그대로 — 경로를 짓지 않는다). */
        void collectPathHashes( vector<uint64>& outListPathHash ) const;

        /**
         * @brief 팩 안의 파일 데이터를 읽어 블록마다 압축을 풀고 CRC32 를 검증해 반환합니다.
         * @param pathHash 64비트 경로 해시
         * @param range 읽을 항목 원본 구간(전체는 `ByteRange::whole()`). 구간만 읽으면 걸친 블록만 디스크에서 읽어 풀고 CRC 를 맞춘다.
         *              저장 방식(`Stored` · `Blocks`)은 모두 블록 단위라 압축 항목도 구간을 읽는다(걸친 블록을 풀고 자른다)
         * @param outBytes 압축을 푼 원본 데이터 버퍼
         * @return 파일(구간)을 읽고 CRC32 무결성 검증에 성공하면 true 입니다. 항목이 없거나 구간이 항목 밖이면(오류 로그) false 이고, 결과는 같은 구간을 통째 읽기에서 자른 것과 같다.
         */
        [[nodiscard]] bool readFile( uint64 pathHash, ByteRange range, vector<uint8>& outBytes ) const;

        /** @brief 가상 상대 경로로 파일(구간)을 읽습니다. 경로 해시를 세어 위 입구로 넘긴다. */
        [[nodiscard]] bool readFile( string_view relativePath, ByteRange range, vector<uint8>& outBytes ) const;

        /** @brief 가상 상대 경로로 텍스트 파일(UTF-8)을 읽습니다. */
        [[nodiscard]] bool readTextFile( string_view relativePath, string& outText ) const;

        /**
         * @brief 항목 하나의 원본 @p range 를 @p io 로 비동기로 읽습니다(전체는 `ByteRange::whole()`, 텍스처 밉 범위는 `TextureMipLayout`). 걸친 블록만 읽고, 압축 해제 · CRC 는 IO 완료를 받은 쪽(엔진은 태스크 워커)에서 한 뒤 @p onComplete 를 부릅니다.
         * @details 리더를 닫거나 지워도 걸린 읽기는 끝납니다(파일 핸들과 항목 정보를 요청이 들고 간다). 항목이 없거나 범위가 항목 밖이면(오류 로그) 아무것도 걸지 않고
         *          유효하지 않은 핸들을 돌려줍니다. 그때 @p onComplete 는 불리지 않습니다.
         * @return 건 읽기의 핸들(취소 · 기다리기). 걸지 않았으면 `isValid() == false` 입니다.
         */
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, uint64 pathHash, ByteRange range, Priority priority, const AssetReadCompleteDelegate& onComplete ) const;

        /** @brief 팩 헤더의 사본입니다(잠금 아래에서 복사한다 — 참조는 `close` 와 겹친다). */
        PackHeader getHeader() const;

        /** @brief DLC 식별자를 반환합니다(0 = 본편, >0 = DLC AppID). */
        uint32 getDLCAppID() const;

        /** @brief 팩에 든 파일 총 개수를 반환합니다. */
        uint32 getFileCount() const;

        /** @brief 연 .pack 파일의 실제 경로의 사본입니다(잠금 아래에서 복사한다). */
        DiskPath getPackPath() const;

        /** @brief 연 .pack 파일이 @p packFilePath 와 같은 디스크 경로면 true 입니다. 마운트 목록을 훑는 비교가 팩마다 경로 사본을 짓지 않게 잠금 아래에서 바로 견준다. */
        [[nodiscard]] bool isPackPath( const DiskPath& packFilePath ) const;

        /** @brief 팩이 적은 마운트 도메인의 사본입니다(`engine` · `common` · `game`). 패치 팩은 빈 글이다(항목이 전체 경로). */
        string getMountDomain() const;

    private:
        /** @brief `_listEntry` 안 번호입니다. */
        using EntryIndex = uint32;

        /** @brief 폴더 나열 색인 한 줄 — 폴더(마지막 '/' 앞, 대소문자 무시) 경로 해시와 그 바로 아래 항목입니다. (폴더 해시, 항목 번호) 순으로 세운다. */
        struct FolderEntry
        {
            uint64     _folderHash{ 0 };
            EntryIndex _entryIndex{ 0 };
        };

        /** @brief 블록 요약을 셀 제공자 칸입니다(.cpp). 리더와 걸린 읽기 계획이 함께 들어, 제공자가 내려갈 때 한 번 비우면 모두 본다. */
        struct DigestProviderSlot;

        /**
         * @brief 항목 하나의 원본 범위를 읽고 풀 때 필요한 것 — 잠금 안에서 찍어 두고 잠금 밖에서 씁니다. 걸친 블록 줄을 사본으로 든다(비동기 완료가 리더보다 오래 산다).
         */
        struct PackReadPlan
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

        /** @brief @p pathHash 를 이진 탐색합니다. 없으면 nullopt 입니다. */
        optional<EntryIndex> findEntryIndex( uint64 pathHash ) const SW_REQUIRES_LOCK( _fileMutex );
        /** @brief 항목 @p entryIndex 의 경로(스트링 풀 안)입니다. 열 때 풀 안의 종결자를 확인했다. */
        string_view getEntryPath( EntryIndex entryIndex ) const SW_REQUIRES_LOCK( _fileMutex );
        /**
         * @brief @p pathHash 항목의 원본 @p range 읽기 계획과 파일 핸들 사본을 잠금 안에서 찍습니다. 구간 판정은 `ByteRange::tryResolveSize` 하나다.
         * @return 항목이 없거나 닫혔으면 `Missing`, 구간이 항목 밖이면 `Invalid` 입니다. 잠금 안이라 로그는 부른 쪽이 남긴다.
         */
        ReadResult makeReadPlan( uint64 pathHash, ByteRange range, PackReadPlan& outPlan, AsyncFileHandle& outFile ) const;
        /**
         * @brief 디스크에서 읽은 걸친 블록의 저장 바이트(@p storedBytes)를 블록마다 풀고 CRC 를 맞춘 뒤 계획의 범위를 @p outBytes 에 담습니다. 동기 · 비동기 읽기가 같은 길을 씁니다.
         * @param packPath 실패 로그에 적을 팩 경로
         */
        static bool decodeStoredBytes( const PackReadPlan& plan, string_view packPath, const vector<uint8>& storedBytes, vector<uint8>& outBytes );

        /**
         * @brief 헤더가 말하는 인덱스 · 블록 표 · 스트링 풀 구역이 실제 파일 안에 있는지 확인합니다.
         * @details 헤더의 수는 파일에서 온 값입니다. 그것을 그대로 믿고 `resize` 하면 손상된 팩
         *          하나가 거대한 할당 요청이 됩니다. `_indexSize` 와 `_fileCount` 가 같은 것을
         *          두 번 말하는 것도 여기서 맞춰 봅니다.
         * @param fileSize 실제 파일 크기입니다(헤더는 마지막 `sizeof( PackHeader )` 바이트다).
         */
        bool validateHeaderGeometry( uint64 fileSize ) const SW_REQUIRES_LOCK( _fileMutex );
        /** @brief FAT 항목 하나가 페이로드 구역 안을 가리키는지, 크기가 다룰 만한지, 블록 줄이 앞 항목에 이어지고 그 누적 끝이 항목 크기와 맞는지 봅니다. */
        bool               validateFileEntry( const PackFileEntryOnDisk& diskEntry, uint64 payloadEnd, uint32 expectedFirstBlock ) const SW_REQUIRES_LOCK( _fileMutex );
        [[nodiscard]] bool loadIndexTable( const PackIndexTrust* pTrust ) SW_REQUIRES_LOCK( _fileMutex );
        /**
         * @brief 항목을 폴더별로 세운 `_listFolderEntry` 를 짓습니다(`loadIndexTable` 이 항목을 다 읽은 뒤 한 번 부릅니다).
         * @details 폴더 나열(`collectFolderEntries`)이 팩 전체를 잠금 안에서 훑지 않고 그 폴더의 항목만 읽게 합니다.
         */
        void populateFolderIndex() SW_REQUIRES_LOCK( _fileMutex );
        /**
         * @brief @p other 의 파일 · 헤더 · 인덱스를 넘겨받고 @p other 를 닫힌 상태(`closeLocked`)로 둡니다. 두 쪽의 `_fileMutex` 를 잡은 채로 부릅니다.
         * @details 이동 생성자와 이동 대입이 함께 씁니다. 멤버를 더하면 여기와 `closeLocked` 만 고칩니다.
         */
        void takeFromLocked( PackReader& other ) SW_REQUIRES_LOCK( _fileMutex, other._fileMutex );
        /** @brief 파일을 닫고 인덱스를 비웁니다(`close` · `open` · 이동 대입의 잠금 안 부분). */
        void closeLocked() SW_REQUIRES_LOCK( _fileMutex );

    private:
        PROPERTY( NoSave )
        mutable mutex _fileMutex;
        PROPERTY( NoSave )
        AsyncFileHandle _file                       SW_GUARDED_BY( _fileMutex ); ///< 위치 지정 읽기 핸들(사본을 든 읽기는 닫힌 뒤에도 끝까지 읽는다)
        DiskPath _packFilePath                      SW_GUARDED_BY( _fileMutex );
        PackHeader _header                          SW_GUARDED_BY( _fileMutex );
        CompressionCodecType _compression           SW_GUARDED_BY( _fileMutex ); ///< 열 때 판정한 헤더의 압축 방식(`_header._compressionType` 을 읽을 때마다 다시 풀지 않는다)
        vector<PackFileEntryOnDisk> _listEntry      SW_GUARDED_BY( _fileMutex ); ///< 디스크 FAT 그대로(경로 해시 오름차순 — 열 때 확인했다)
        vector<PackBlockEntryOnDisk> _listBlock     SW_GUARDED_BY( _fileMutex ); ///< 디스크 블록 표 그대로
        vector<FolderEntry> _listFolderEntry        SW_GUARDED_BY( _fileMutex ); ///< (폴더 해시, 항목 번호) 오름차순. `populateFolderIndex` 가 짓고 읽기만 한다
        string _mountDomain                         SW_GUARDED_BY( _fileMutex ); ///< 스트링 풀 맨 앞의 마운트 도메인
        vector<utf8> _stringPoolBytes               SW_GUARDED_BY( _fileMutex );
        vector<PackDigest> _listBlockDigest         SW_GUARDED_BY( _fileMutex ); ///< 블록 해시 표. 신뢰를 받아 열었을 때만 든다(신뢰 없이는 쓰지 않는다)
        shared_ptr<DigestProviderSlot> _pDigestSlot SW_GUARDED_BY( _fileMutex ); ///< 신뢰를 받아 열었으면 있다. 있으면 요약 없이는 읽지 않는다
    };
} // namespace sw
