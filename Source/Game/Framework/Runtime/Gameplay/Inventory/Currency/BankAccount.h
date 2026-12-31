/**
 * @file BankAccount.h
 * @brief 은행 계좌 하나입니다. 예금 · 인출 · 송금 · 대출 · 상환과 하루 단위 이자를 다룹니다. 지갑(`Wallet`)은 빌려 받습니다.
 * @details 싱글 · 로컬용입니다(세이브에 싣는다). 온라인의 돈은 서버 원장이 정본이라 이 계좌를 쓰지 않는다. 이자는 정수(만분율)로 셈해 같은 날 수면 같은 잔액이 나온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Wallet;

    /** @brief 은행 조작의 결과입니다. */
    ENUM()
    enum class BankResult : uint8
    {
        Ok = 0,
        InvalidAmount,
        NotEnoughMoney,   ///< 지갑이 모자라다
        NotEnoughSavings, ///< 예금이 모자라다
        OverLoanLimit,
        NoDebt,
        Overflow, ///< 받는 쪽 잔액이 int64 를 넘는다
        Count,
    };

    /**
     * @class BankAccount
     * @brief 계좌 하나의 예금과 빚입니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API BankAccount
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 계좌의 통화 · 이율 · 대출 한도입니다. 이율은 하루 만분율(100 = 1%)입니다. */
        REFLECT( DevReflect )
        struct Rules
        {
            REFLECT_BODY( DevReflect );
            hashed_string _currency{};
            int64         _loanLimit{ 0 };
            int32         _depositRate{ 0 };
            int32         _loanRate{ 0 };
        };

        static constexpr StateFormatDesc kStateFormat{ "BANK" };
        /** @brief 만분율의 분모입니다. */
        static constexpr int64 kRateScale = 10000;

        explicit BankAccount( const Rules& terms );

        BankResult deposit( Wallet& wallet, int64 amount );
        BankResult withdraw( Wallet& wallet, int64 amount );
        /** @brief 예금에서 @p target 의 예금으로 옮깁니다(송금). */
        BankResult transferTo( BankAccount& target, int64 amount );
        /** @brief 빌려 지갑에 넣습니다. 지금 빚과 더해 한도를 넘으면 `OverLoanLimit` 입니다(이자로 넘어간 빚도 센다). */
        BankResult borrow( Wallet& wallet, int64 amount );
        /** @brief 지갑에서 갚습니다. 빚보다 많이 적으면 빚만큼만 냅니다. */
        BankResult repay( Wallet& wallet, int64 amount );
        /** @brief 하루 이자를 붙입니다. 예금 이자는 내림, 대출 이자는 올림이고 int64 끝에서 멈춥니다. */
        void advanceDay();

        int64 getSavings() const { return _savings; }
        int64 getDebt() const { return _debt; }

        SW_DECLARE_STATE_IO();

    private:
        static int64 addInterest( int64 amount, int32 rate, bool bRoundUp );

    private:
        Rules _terms;
        int64 _savings;
        int64 _debt;
    };
} // namespace sw
