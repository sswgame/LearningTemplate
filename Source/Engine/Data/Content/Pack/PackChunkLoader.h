/**
 * @file PackChunkLoader.h
 * @brief 미뤄 둔 청크(`PackChunkManifest`)를 씬을 열 때 받고 마운트합니다 — 언리얼 청크 pak 설치(ChunkInstall) · 유니티 Addressables 의 번들 로드 자리.
 * @details 씬 열기(`SceneSubsystem`)가 로드를 띄우기 전에 `prepareScene` 을 프레임마다 묻는다. 팩 파일이 디스크(데스크톱 · Android 의 팩 폴더 `chunks/`)에 있으면 바로
 *          마운트할 차례이고, 없으면 받기(`IPackChunkSource` — 웹은 페이지 옆 `Packs/chunks/` 에서 fetch 해 가상 파일 시스템에 쓴다)를 건다. 마운트(팩 색인 읽기)는
 *          부르는 쪽이 작업 스레드에서 `mountPacks` 로 한다 — 게임 스레드가 파일을 읽지 않는다. 모두 마운트되면 `Ready` 다.
 *          한 번 마운트한 청크는 내리지 않는다(언리얼 pak 마운트와 같다 — 다시 여는 씬이 다시 받지 않는다).
 *          받기는 단조 시계로 만료를 재고(`kFetchTimeout`), 진 받기는 간격을 늘리며 `kMaxFetchCount` 번까지 다시 건다. 콜백을 끝내 부르지 않는 받기가
 *          씬 열기를 영원히 `Pending` 으로 묶지 않고, 끊긴 망에 매 프레임 다시 받지 않는다(언리얼 ChunkDownloader 의 재시도 횟수 · 시한과 같은 자리).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PackChunkPackFile;
    class PackManager;

    /** @brief 팩 하나의 받기가 끝났습니다(성공이면 true). 받은 팩을 돌려줘 콜백이 이름(글)을 캡처하지 않는다. 아무 스레드에서나 올 수 있다. */
    SW_DECLARE_DELEGATE( void, PackChunkFetchDoneDelegate, const PackChunkPackFile&, bool );

    /**
     * @class IPackChunkSource
     * @brief 팩 폴더에 없는 청크 팩을 받아 그 자리에 씁니다. 웹만 있다(`createPlatformSource`) — 그 밖의 플랫폼은 팩이 늘 팩 폴더에 있다.
     */
    class SW_API IPackChunkSource
    {
    public:
        virtual ~IPackChunkSource() = default;
        /**
         * @brief 팩 @p pack 을 받아 @p localPath 에 쓰고 @p onDone 에 @p pack 을 넘겨 부릅니다(받기 · 쓰기 실패면 이유를 남기고 false).
         * @details 받은 바이트의 크기 · SHA-256 이 @p pack 과 다르면 쓰지 않고 false 다(`PackChunkPackFile::matchesBytes`).
         */
        virtual void fetch( const PackChunkPackFile& pack, const AbsolutePath& localPath, PackChunkFetchDoneDelegate onDone ) = 0;
        /** @brief 이 플랫폼의 받기입니다. 받을 곳이 없는 플랫폼(팩이 디스크에 있다)은 nullptr 입니다. */
        static unique_ptr<IPackChunkSource> createPlatformSource();
    };

    /**
     * @class PackChunkLoader
     * @brief 파일 머리말 참고.
     */
    class SW_API PackChunkLoader
    {
    public:
        /** 받기 하나가 끝나야 하는 시한입니다. 넘으면 진 받기로 본다(늦게 온 콜백은 버린다). */
        static constexpr Duration kFetchTimeout = Duration::fromSeconds( 60 );
        /** 팩 하나에 거는 받기의 최대 수입니다. 다 지면 이 실행에서는 그 팩이 필요한 씬마다 `Failed` 다. */
        static constexpr uint32 kMaxFetchCount = 3;
        /** 진 받기 뒤 다시 걸기까지의 간격입니다. 진 횟수만큼 곱한다. */
        static constexpr Duration kRetryDelay = Duration::fromSeconds( 2 );

        /**
         * @param packs 청크 목록 · 팩 폴더를 받은(`mountPackFolder`) 관리자 — 이것보다 오래 산다
         * @param clock 받기 시한 · 다시 걸기 간격을 재는 단조 시계(운영은 `ClockReference::realTime()`, 테스트는 `ManualClock`) — 이것보다 오래 산다
         */
        PackChunkLoader( PackManager& packs, unique_ptr<IPackChunkSource> pSource, ClockReference clock );

        /**
         * @brief 씬 @p sceneID 가 쓰는 미룬 청크를 준비합니다(게임 스레드). 받은 팩 가운데 이번에 마운트할 것을 @p outListToMount 에 담는다 — 부르는 쪽이 `mountPacks` 로 마운트한다.
         * @details 팩 폴더에 없고 받기도 없으면(데스크톱 패키지에 그 청크가 빠졌다) `Failed` 다. 받기가 시한을 넘거나 지면 그 요청은 `Failed` 이고,
         *          다음 요청은 다시 걸 간격이 지날 때까지 `Pending` 이다. 받기를 `kMaxFetchCount` 번 다 지면 `Failed` 다.
         */
        [[nodiscard]] AsyncLoadState prepareScene( string_view sceneID, vector<string>& outListToMount );
        /** @brief `prepareScene` 이 넘긴 팩을 마운트합니다(작업 스레드). 마운트하지 못한 팩은 오류를 남기고 실패로 적는다(그 씬의 다음 준비가 `Failed`). */
        void mountPacks( const vector<string>& listPackFileName );

    private:
        ENUM()
        enum class FileState : uint8
        {
            Unknown,     ///< 아직 보지 않았다
            Fetching,    ///< 받는 중
            Local,       ///< 팩 폴더에 있다 — 마운트할 차례
            MountQueued, ///< 작업 스레드가 마운트하는 중
            Mounted,
            Failed,
        };
        /** @brief 팩 파일 하나의 상태와 받기 기록입니다. */
        struct PackEntry
        {
            FileState            _state{ FileState::Unknown };
            uint32               _fetchCount{ 0 }; ///< 건 받기 수. 콜백은 자기 번호가 지금 받기일 때만 적는다(만료된 받기의 늦은 콜백을 버린다)
            MonotonicNanoseconds _fetchDeadline{}; ///< `Fetching` 이 끝나야 하는 시각
            MonotonicNanoseconds _retryAt{};       ///< 진 받기 뒤 다음 받기를 걸 수 있는 시각
        };
        /** @brief 받기 콜백이 이 객체보다 늦게 올 수 있어 상태 표는 함께 든다. */
        struct SharedState
        {
            mutex                                      _mutex;
            unordered_map<string, PackEntry> _mapEntry SW_GUARDED_BY( _mutex ); ///< 팩 파일 이름 → 상태
        };

        PackManager&                 _packs;
        unique_ptr<IPackChunkSource> _pSource;
        ClockReference               _clock;
        shared_ptr<SharedState>      _pShared;
    };
} // namespace sw
