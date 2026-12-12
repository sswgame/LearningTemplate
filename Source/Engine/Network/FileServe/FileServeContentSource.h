/**
 * @file FileServeContentSource.h
 * @brief 장치가 PC 의 쿠킹한 팩 폴더를 HTTP 로 받아 읽는 콘텐츠 소스입니다(개발 전용 — `py -3 -m Scripts pack-file-server`).
 * @details 다시 구운 팩을 APK 를 다시 묶지 않고 장치에서 읽는다 — ezEngine Fileserve · 언리얼 쿡 데이터 스트리밍(Zen)과 같은 자리다.
 *          받은 파일은 앱 전용 폴더의 거울(`mirrorRoot`)에 두고 디스크 소스로 읽는다. 거울 곁 도장(`<파일>.fsstamp` — 크기와 PC 의 수정 시각)이 서버의 것과 같으면 다시 받지 않는다.
 *          상태를 기억하지 않고 열 때마다 서버에 묻는다 — 실행 중 다시 구운 팩은 다음 열기가 받는다(이미 연 핸들은 원자 교체 전의 파일을 끝까지 읽는다).
 *          비동기 읽기의 받기는 `AsyncFileIOSubsystem` 백엔드 스레드가 하고, 같은 파일은 한 스레드만 받는다(언리얼 `FNetworkPlatformFile::EnsureFileIsLocal` 과 같은 자리).
 *          파일은 1 MiB 이하 구간으로 나눠 받아(`/file?offset=&size=` — 장치 HTTP 클라이언트의 본문 상한) 임시 파일 + 원자 교체로 쓴다. 걸린 폴더 밖 경로는 없는 파일이다.
 *          서버 응답은 믿지 않는다: 목록 이름에 구분자 · `..` 가 있으면 그 목록을 거절하고(거울 밖에 쓰지 않는다), 숫자 칸이 틀리면 없는 파일로 본다.
 *          전송은 엔진의 `IHTTPClient` 계약이다(장치는 개발 전용 평문 클라이언트 `Dev/Engine/Network/PlainHTTPClient`, 테스트는 가짜). 기동(`AndroidMain`)이 `-fileserve=<주소>` 일 때만 창구 `IFileServeMount` 로 건다(배포 구성에는 없다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Network/SecureURL.h"

#include "Foundation/File/IContentFileSource.h"

#include <condition_variable>

namespace sw
{
    struct ByteRange;
    class IHTTPClient;

    /**
     * @class FileServeContentSource
     * @brief 파일 시스템 경로 @p mountRoot 아래를 Fileserve 서버의 루트로 옮겨 읽습니다. 파일 머리말 참고.
     */
    class SW_API FileServeContentSource final : public IContentFileSource
    {
    public:
        /** @brief 한 번에 받는 구간의 끝입니다 — 장치 HTTP 클라이언트의 응답 본문 상한(1 MiB)과 서버의 `MAX_CHUNK_BYTES` 와 같다. */
        static constexpr uint64 kChunkBytes = uint64{ 1024 } * 1024;
        /** @brief 서버가 알린 파일 크기의 상한입니다 — 그 위는 없는 파일로 보고 받지 않는다(거울 디스크를 채우지 않게). 가장 큰 쿠킹 팩은 1.3 GB 다. */
        static constexpr uint64 kMaxFileBytes = uint64{ 8 } * constant::memory::kBytesPerGigabyte;
        /** @brief 거울 파일 곁 도장의 확장자입니다. */
        static constexpr const utf8* kStatExtension = ".fsstamp";

        /**
         * @param client 호출자가 소유한다. 이 소스보다 오래 살아야 한다. 여러 스레드가 불러도 되는 것이어야 한다(`PlainHTTPClient` 는 요청마다 연결 하나라 상태가 없다).
         * @param baseURL 서버 주소(`http://127.0.0.1:1112` — 끝 `/` 없음)입니다. 평문은 개발 빌드의 루프백만 담긴다(USB · 무선 adb 는 `adb reverse`). 요청 주소는 이 주소의 `parseSameOrigin` 으로만 만든다.
         * @param mountRoot 엔진이 묻는 폴더 경로(`ProcessRoots::_packs`)입니다.
         * @param mirrorRoot 받은 파일을 둘 쓰기 가능한 폴더(앱 전용 폴더 아래)입니다.
         */
        FileServeContentSource( IHTTPClient& client, const SecureURL& baseURL, const DiskPath& mountRoot, const AbsolutePath& mirrorRoot );

        AsyncFileHandle open( const DiskPath& path ) const override;
        bool            isFile( const DiskPath& path ) const override;
        bool            isFolder( const DiskPath& path ) const override;
        bool            collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override;
        bool            readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override;
        bool            readTextFile( const DiskPath& path, string& outText ) const override;
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete ) const override;

        /** @brief 이 소스가 받은 구간 수입니다(진단 · 테스트 — 도장이 맞으면 늘지 않는다). */
        const DevCounter& getReceivedChunkCount() const { return _receivedChunkCount; }

    private:
        /** @brief 서버가 답한 자원의 종류입니다. */
        enum class RemoteKind : uint8
        {
            Missing,
            File,
            Folder,
        };

        /** @brief `/stat` 의 답입니다. */
        struct RemoteStat
        {
            uint64     _sizeBytes{ 0 };
            uint64     _modifiedNanos{ 0 };
            RemoteKind _kind{ RemoteKind::Missing };

            bool operator==( const RemoteStat& other ) const { return _sizeBytes == other._sizeBytes && _modifiedNanos == other._modifiedNanos && _kind == other._kind; }
        };

        /** @brief 경로 @p path 를 서버 상대 경로로 옮깁니다. 걸린 폴더 밖이면 false 입니다. */
        [[nodiscard]] bool tryMapToRelative( string_view path, string& outRelative ) const;
        /** @brief 상대 경로의 지금 서버 상태를 묻습니다. */
        RemoteStat requestRemoteStat( const string& relative ) const;
        /** @brief 경로 @p path 를 거울에 받아 둔 경로를 @p outMirrorPath 에 담습니다. 없는 파일 · 받지 못함이면 false 입니다. 다른 스레드가 같은 파일을 받는 중이면 기다린다. */
        [[nodiscard]] bool ensureMirrored( string_view path, AbsolutePath& outMirrorPath ) const;
        /** @brief 거울의 도장이 서버와 다르면 받습니다. 같은 @p relative 를 두 스레드가 함께 부르지 않는다(`ensureMirrored` 가 지킨다). */
        [[nodiscard]] bool refreshMirror( const string& relative, const AbsolutePath& mirrorPath ) const;
        /** @brief 파일 하나를 구간으로 받아 @p mirrorPath 에 원자적으로 씁니다. */
        [[nodiscard]] bool downloadFile( const string& relative, uint64 sizeBytes, const AbsolutePath& mirrorPath ) const;
        /** @brief GET 하나를 보내고 성공 본문을 담습니다. 404 는 @p outbMissing 을 켜고 false 입니다. */
        [[nodiscard]] bool fetch( const string& url, vector<uint8>& outBody, bool& outbMissing ) const;

    private:
        IHTTPClient&                                   _client;
        SecureURL                                      _baseURL;
        DiskPath                                       _mountRoot;  ///< 엔진이 묻는 폴더(`ProcessRoots::_packs`)
        AbsolutePath                                   _mirrorRoot; ///< 구분자를 `/` 로 맞추고 끝 구분자를 뗀 경로
        DiskContentFileSource                          _disk;
        mutable mutex                                  _mutex;
        mutable std::condition_variable_any            _mirrorCv;               ///< 파일 하나의 받기가 끝났다(`_uniqueMirroring` 에서 빠졌다)
        mutable unordered_set<string> _uniqueMirroring SW_GUARDED_BY( _mutex ); ///< 지금 한 스레드가 거울을 맞추는 상대 경로
        mutable DevCounter                             _receivedChunkCount;
    };

    /**
     * @class IFileServeMount
     * @brief 기동이 `-fileserve=<주소>` 로 팩 폴더를 Fileserve 서버로 옮기는 창구입니다. 엔진이 서기 전(첫 팩을 읽기 전)에 부른다.
     * @details 구현(평문 전송 `PlainHTTPClient` 과 설정 읽기)은 EngineDev 의 정적 등록 하나다. 배포는 EngineDev 를 짓지 않아 창구가 없고 기동은 APK 팩만 읽는다.
     *          정적 등록이라 엔진 서비스 없이도 찾는다 — 기동(`AndroidMain`)은 개발 헤더를 보지 않는다.
     */
    class SW_API IFileServeMount
    {
    public:
        virtual ~IFileServeMount() = default;

        /**
         * @brief 명령줄(@p argc · @p argv, 끝은 nullptr)에 `-fileserve=<주소>` 가 있으면 팩 폴더를 그 서버로 옮기는 소스를 만듭니다. 없으면 nullptr 입니다.
         * @param appDataRoot 받은 파일의 거울을 둘 쓰기 가능한 앱 폴더입니다.
         * @details 주소 · 설정이 틀리면 멈춘다(APK 팩으로 대신하지 않는다). 소스는 부른 쪽이 앱이 도는 동안 쥔다.
         */
        [[nodiscard]] virtual unique_ptr<IContentFileSource> mount( int32 argc, utf8* argv[], const AbsolutePath& appDataRoot ) const = 0;

        /** @brief 걸린 창구입니다. 배포는 EngineDev 가 없어 nullptr 이고, 개발 구성에서 창구가 없으면 멈춘다(`-fileserve` 를 조용히 무시하지 않는다). */
        [[nodiscard]] static const IFileServeMount* find();
        /** @brief 창구를 겁니다(정적 등록자가 부른다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 false 입니다. */
        [[nodiscard]] static bool attach( const IFileServeMount* pMount );
        /** @brief 걸린 창구를 뗍니다(건 이미지가 내려갈 때). */
        static void detach( const IFileServeMount* pMount );

        /** @struct Registrar @brief EngineDev 가 정적 객체로 창구를 겁니다(이미지에 하나). */
        struct Registrar final : StaticRegistrar<const IFileServeMount*>
        {
            explicit Registrar( const IFileServeMount& mount )
                : StaticRegistrar{ &mount, &IFileServeMount::attach, &IFileServeMount::detach }
            {
            }
        };
    };
} // namespace sw
