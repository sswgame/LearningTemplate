/**
 * @file ShooterMatchState.h
 * @brief 슈터 전용 서버가 저장해 두는 경기 상태입니다(계정마다 처치 · 쓰러짐 · 체력 · 자리 · 점수 제출 여부). 저장 창구는 `IMatchStateStore` 입니다.
 * @details 적 · 웨이브 · 감독 · 탄약 · 날아가는 탄은 싣지 않습니다 — 재시작한 서버는 적을 처음부터 내고, 사람의 기록과 자리만 잇습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 저장한 사람 하나입니다. */
    struct ShooterMatchSeat
    {
        uint64  _accountID{ 0 };
        uint64  _matchID{ 0 }; ///< 저장할 때 명단의 경기다. 다시 앉을 때 다른 경기면 버린다
        uint32  _killCount{ 0 };
        int32   _downCount{ 0 };
        float32 _health{ 0.0f };
        float3  _feet{ 0.0f, 0.0f, 0.0f };
        uint8   _bScoreReported{ SW_FALSE };
        uint8   _bOut{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 저장 바이트의 형식입니다. */
    struct ShooterMatchState
    {
        static constexpr uint8 kVersion = 1;

        vector<ShooterMatchSeat> _listSeat{};

        /** @brief 바이트로 씁니다(@p outBytes 를 비우고 채운다). */
        void encode( vector<uint8>& outBytes ) const;
        /** @brief 바이트를 읽습니다. 형식 판이 다르거나, 자리 수가 @p maxSeatCount 를 넘거나, 잘렸거나, 유한하지 않은 수가 있으면 false 이고 비웁니다. */
        [[nodiscard]] bool decode( const vector<uint8>& bytes, uint32 maxSeatCount );
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 넷 폰이 드는 저장 · 복구의 진행 상태입니다. */
    struct ShooterMatchSaveState
    {
        ShooterMatchState _pending{};              ///< 읽었고 아직 다시 들어오지 않은 사람들
        Subscription      _withdrawSubscription{}; ///< 서버 키트가 내려가기 직전의 마지막 저장
        uint32            _lastSaveTick{ 0 };
        uint8             _bLoaded{ SW_FALSE };        ///< 지난 상태를 읽었다
        uint8             _bSaveRequested{ SW_FALSE }; ///< 주기를 기다리지 않고 저장한다(점수 제출 · 사람이 나감)
        uint8             _bClosed{ SW_FALSE };        ///< 마지막 저장 뒤다. 더 쓰지 않는다
    };
} // namespace sw
