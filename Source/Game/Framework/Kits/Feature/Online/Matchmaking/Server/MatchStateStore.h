/**
 * @file MatchStateStore.h
 * @brief `IMatchStateStore` 의 서버 구현입니다. 서비스 저장소의 표 하나에 서버 id 마다 레코드 하나를 둡니다.
 * @details 레코드는 [형식 판 u32][순번 u64(쓴 시각 ms)][게임 바이트] 입니다. 지우기는 게임 바이트가 빈 레코드를 쓰는 것입니다.
 *          일이 순서를 바꿔 끝나도 낮은 순번이 높은 순번을 덮지 못합니다(저장소 일의 실행 순서에 기대지 않는다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/IMatchStateStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 경기 상태 저장의 운영 값입니다(서버 설정 `MatchmakingKitConfig::_matchState` — 값이 없으면 기동 오류). */
    REFLECT()
    struct MatchStatePolicy
    {
        REFLECT_BODY();
        /** @brief 게임이 주기 저장하는 간격(밀리초)입니다. 서버가 죽으면 잃는 진행의 상한이다. */
        PROPERTY( Required, Min = 1000, Max = 600000, Units = ms )
        Duration _saveInterval{};
        /** @brief 저장한 상태를 되살리는 수명(밀리초)입니다. 넘으면 버린다(그때는 매칭이 그 경기를 이미 접었다). */
        PROPERTY( Required, Min = 1000, Max = 86400000, Units = ms )
        Duration _lifetime{};
        /** @brief 게임 바이트의 상한입니다. */
        PROPERTY( Required, Min = 64, Max = 65536 )
        int32 _maxBytes{ 0 };
    };
} // namespace sw

namespace sw
{
    class MatchServerAgent;
    class ServiceStore;

    /**
     * @class MatchStateStore
     * @brief 저장소 일로 경기 상태를 쓰고 읽습니다. 공개 함수는 서버 루프 스레드에서 부릅니다.
     */
    class SW_KIT_SERVER_API MatchStateStore final : public IMatchStateStore
    {
    public:
        static constexpr const utf8* kTableName     = "match_state";
        static constexpr uint32      kRecordVersion = 1;

        /** @brief 저장소 일과 나눠 드는 상태입니다(일이 이 객체보다 늦게 끝날 수 있다). */
        struct Shared
        {
            mutable mutex _mutex{};
            vector<uint8> _loaded{};
            uint64        _loadedSequence{ 0 };
            int32         _pendingCount{ 0 };
            bool          _bLoaded{ false }; ///< NOLINT(sw-bool-flag): 기본값을 가진 집합체다
        };

        MatchStateStore();

        /** @brief 저장소와 키(서버 id) · 운영 값을 받습니다. @p pAgent 는 명단을 가진 객체이며 없을 수 있습니다(테스트). */
        void initialize( ServiceStore* pStore, uint64 serverID, const MatchStatePolicy& policy, const MatchServerAgent* pAgent );
        /** @brief 지난 상태를 읽기 시작합니다. 끝나면 `tryGetLoaded` 가 true 입니다. */
        void startLoading( UnixMilliseconds now );
        /** @brief 아직 끝나지 않은 저장소 일의 수입니다. */
        int32 getPendingCount() const;

        [[nodiscard]] bool tryGetLoaded( vector<uint8>& outBytes ) const override;
        Duration           getSaveInterval() const override { return _policy._saveInterval; }
        void               save( const vector<uint8>& bytes, UnixMilliseconds now ) override;
        void               remove( UnixMilliseconds now ) override;
        void               flush() override;
        uint64             findMatchID( AccountID accountID ) const override;

    private:
        void submitWrite( vector<uint8> bytes, UnixMilliseconds now );

    private:
        shared_ptr<Shared>      _pShared;
        MatchStatePolicy        _policy;
        string                  _key;
        ServiceStore*           _pStore;
        const MatchServerAgent* _pAgent;
        uint64                  _lastSequence;
    };
} // namespace sw
