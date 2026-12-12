/**
 * @file LocalPlatformServices.h
 * @brief 스토어 SDK 없이 도는 플랫폼 서비스입니다. 업적 · 통계 · 리치 프레전스는 `platform/` 슬롯에, 클라우드 파일은 `cloud/<이름>` 슬롯에 둡니다(로컬 저장소 `ILocalStore` 하나).
 * @details - 스토어에 올리기 전의 개발 빌드와 스토어 밖 배포(직접 내려받기)가 같은 게임 코드로 돈다(`IPlatformServices` 만 부른다). 스팀 SDK 는 라이선스 · 외부 계정이 걸려
 *            저장소가 링크하지 않는다(`SteamPlatformServices` 는 다리만 받는다).
 *          - 플레이어 진행이 디스크로 가는 길은 슬롯 저장소뿐이라 봉투 체크섬 · 직전 세대 · 내구 쓰기를 세이브와 같이 받는다(언리얼 `ISaveGameSystem` 슬롯 자리).
 *          - 쓰기는 모아 두었다가 `update` 에서 슬롯에 맡긴다(스팀 `StoreStats` 가 바뀐 통계를 묶어 보내는 것과 같다). 클라우드 파일은 바로 맡긴다. 실패는 완료에서 경고하고 다음 `update` 에 다시 쓴다.
 *            잇단 실패가 `kMaxWriteRetries` 에 닿으면 오류 하나를 남기고 스스로 다시 쓰지 않는다(읽기 전용 · 가득 찬 디스크에서 프레임마다 쓰고 경고하지 않게). 다음 바뀜은 그대로 쓴다.
 *          - 읽기는 완료를 기다린다. `IPlatformServices` 가 동기 모양이고(스팀 `FileRead` 도 동기) 읽는 때는 시작과 카탈로그 다시 읽기뿐이다.
 *            저장소가 요청을 잃거나(남은 일 0) `kReadTimeoutMs` 안에 끝내지 못하면 IOError 로 본다. 바닥이 멈춰도 게임 스레드가 영영 서지 않는다.
 *          - 로그인 티켓은 없다(`requestAuthTicket` 이 false) — 로컬 플랫폼에는 서버가 확인할 계정이 없다. 서버 로그인은 계정 키트의 암호 로그인을 쓴다.
 *          언리얼 `OnlineSubsystemNull`, 유니티 Game Services 의 로컬 에뮬레이션 자리다(기억에 의존).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"
#include "Game/Framework/Runtime/Online/Platform/IPlatformServices.h"

namespace sw
{
    /**
     * @class LocalPlatformServices
     * @brief 로컬 저장소 하나에 플랫폼 상태를 두는 `IPlatformServices` 입니다. 게임 스레드에서 씁니다.
     */
    class SW_GAME_API LocalPlatformServices final : public IPlatformServices
    {
    public:
        static constexpr const utf8* kAchievementsSlot = "platform/achievements"; ///< 푼 업적 id 를 한 줄에 하나
        static constexpr const utf8* kStatsSlot        = "platform/stats";        ///< `id=값` 한 줄에 하나
        static constexpr const utf8* kPresenceSlot     = "platform/presence";     ///< `키=값` 한 줄에 하나
        static constexpr const utf8* kCloudSlotPrefix  = "cloud/";
        static constexpr uint8       kMaxWriteRetries  = 3;     ///< 잇단 쓰기 실패를 몇 번까지 다시 쓰고 경고할지(성공하면 0 부터 다시 센다)
        static constexpr int64       kReadTimeoutMs    = 10000; ///< 읽기 하나를 기다리는 시한(밀리초). 플랫폼 슬롯은 몇 KB 라 넘으면 바닥이 멈춘 것이다

        /** @param store 플랫폼 상태를 둘 저장소입니다(소유한다). 지난 실행이 푼 업적 · 통계를 읽어 이어 갑니다. 소멸하면 남은 쓰기를 마친다. */
        explicit LocalPlatformServices( unique_ptr<ILocalStore> store );

        const utf8* getStoreName() const override { return PlatformStoreName::kLocal; }
        bool        unlockAchievement( string_view achievementID ) override;
        bool        setStat( string_view statID, int64 value ) override;
        /** @brief `cloud/<fileName>` 이 슬롯 이름 규칙(`ILocalStore::isValidSlotName`)을 어기면 false 입니다. 쓰기는 맡기기만 한다(실패는 완료에서 경고). */
        bool writeCloudFile( string_view fileName, const vector<uint8>& bytes ) override;
        bool readCloudFile( string_view fileName, vector<uint8>& outBytes ) override;
        bool setRichPresence( string_view key, string_view value ) override;
        bool requestAuthTicket( string_view identity, vector<uint8>& outTicket ) override;
        /** @brief 끝난 쓰기를 거두고, 바뀐 업적 · 통계 · 프레전스를 슬롯에 맡깁니다. */
        void update() override;

        const vector<string>& getUnlockedAchievements() const { return _listUnlocked; }
        /** @brief 플랫폼이 가진 통계 값입니다. 없으면 0 입니다. */
        int64 getStat( string_view statID ) const;

    private:
        /** @brief 한 줄에 하나인 글의 이름 칸으로 쓸 수 있는지 봅니다 — 비지 않고, 줄바꿈 · `=` · 앞뒤 공백이 없다(있으면 다음 실행이 다른 이름으로 읽는다). */
        [[nodiscard]] static bool isPlainKey( string_view key );
        /** @brief 슬롯 하나를 읽고 완료를 기다립니다. 그동안 온 쓰기 완료는 `handleWriteCompletion` 으로 넘긴다. 저장소가 요청을 잃었거나 시한이 지나면 IOError 완료입니다. */
        [[nodiscard]] LocalStoreCompletion readSlot( string_view slot );
        /**
         * @brief 글 슬롯을 읽습니다. 없으면 처음 실행이라 빈 글로 true 입니다.
         * @details 있는데 읽지 못했으면(직전 세대도 깨짐) 알리고 false 다. 그 실행은 그 슬롯을 쓰지 않는다(쓰면 지난 기록을 빈 것으로 덮는다).
         */
        [[nodiscard]] bool readTextSlot( const utf8* pSlot, string& outText );
        void               writeTextSlot( const utf8* pSlot, string_view text );
        [[nodiscard]] bool readKeyValueSlot( const utf8* pSlot, map<string, string>& outMapValue );
        void               writeKeyValueSlot( const utf8* pSlot, const map<string, string>& mapValue );
        /** @brief 끝난 요청을 기다리지 않고 거둡니다. */
        void pollWriteCompletions();
        /** @brief 실패한 쓰기를 알리고, 업적 · 통계 · 프레전스 슬롯이면 다음 `update` 에 다시 쓰도록 표시합니다. 잇단 실패가 `kMaxWriteRetries` 에 닿으면 멈춘다. */
        void handleWriteCompletion( const LocalStoreCompletion& completion );

    private:
        unique_ptr<ILocalStore> _store;
        vector<string>          _listUnlocked;
        map<string, string>     _mapStat;
        map<string, string>     _mapPresence;
        uint8                   _bAchievementsDirty : 1;
        uint8                   _bStatsDirty        : 1;
        uint8                   _bPresenceDirty     : 1;
        uint8                   _bAchievementsKept  : 1; ///< 업적 슬롯을 읽었거나 없었다(0 이면 있는데 읽지 못해 쓰지 않는다)
        uint8                   _bStatsKept         : 1; ///< 통계 슬롯을 읽었거나 없었다(0 이면 있는데 읽지 못해 쓰지 않는다)
        [[maybe_unused]] uint8  _reserved           : 3;
        uint8                   _failedWriteStreak; ///< 성공 없이 잇단 쓰기 실패 수(`kMaxWriteRetries` 에서 멈춘다)
    };
} // namespace sw
