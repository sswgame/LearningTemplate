#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/BankAccount.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    BankAccount::BankAccount( const BankTerms& terms )
        : _terms{ terms }
        , _savings{ 0 }
        , _debt{ 0 }
    {
    }

    BankResult BankAccount::deposit( Wallet& wallet, int64 amount )
    {
        if ( amount <= 0 )
            return BankResult::InvalidAmount;
        if ( _savings > MathUtil::kMaxInt64 - amount )
            return BankResult::Overflow;
        if ( wallet.trySpend( _terms._currency, amount ) == false )
            return BankResult::NotEnoughMoney;
        _savings += amount;
        return BankResult::Ok;
    }

    BankResult BankAccount::withdraw( Wallet& wallet, int64 amount )
    {
        if ( amount <= 0 )
            return BankResult::InvalidAmount;
        if ( amount > _savings )
            return BankResult::NotEnoughSavings;
        if ( wallet.getBalance( _terms._currency ) > MathUtil::kMaxInt64 - amount || wallet.add( _terms._currency, amount ) == false )
            return BankResult::Overflow;
        _savings -= amount;
        return BankResult::Ok;
    }

    BankResult BankAccount::transferTo( BankAccount& target, int64 amount )
    {
        if ( amount <= 0 || &target == this )
            return BankResult::InvalidAmount;
        if ( amount > _savings )
            return BankResult::NotEnoughSavings;
        if ( target._savings > MathUtil::kMaxInt64 - amount )
            return BankResult::Overflow;
        _savings -= amount;
        target._savings += amount;
        return BankResult::Ok;
    }

    BankResult BankAccount::borrow( Wallet& wallet, int64 amount )
    {
        if ( amount <= 0 )
            return BankResult::InvalidAmount;
        if ( amount > _terms._loanLimit - _debt )
            return BankResult::OverLoanLimit;
        if ( wallet.getBalance( _terms._currency ) > MathUtil::kMaxInt64 - amount || wallet.add( _terms._currency, amount ) == false )
            return BankResult::Overflow;
        _debt += amount;
        return BankResult::Ok;
    }

    BankResult BankAccount::repay( Wallet& wallet, int64 amount )
    {
        if ( amount <= 0 )
            return BankResult::InvalidAmount;
        if ( _debt <= 0 )
            return BankResult::NoDebt;
        const int64 paid = MathUtil::min( amount, _debt );
        if ( wallet.trySpend( _terms._currency, paid ) == false )
            return BankResult::NotEnoughMoney;
        _debt -= paid;
        return BankResult::Ok;
    }

    int64 BankAccount::addInterest( int64 amount, int32 rate, bool bRoundUp )
    {
        if ( amount <= 0 || rate <= 0 )
            return amount;
        // amount * rate 는 int64 를 넘을 수 있어 몫과 나머지로 나눠 셈한다
        const int64 wholePart = amount / kRateScale;
        if ( wholePart > MathUtil::kMaxInt64 / rate )
            return MathUtil::kMaxInt64;
        const int64 remainder = ( amount % kRateScale ) * rate;
        int64       interest  = wholePart * rate + remainder / kRateScale;
        if ( bRoundUp && remainder % kRateScale != 0 )
            ++interest;
        return interest > MathUtil::kMaxInt64 - amount ? MathUtil::kMaxInt64 : amount + interest;
    }

    void BankAccount::advanceDay()
    {
        _savings = addInterest( _savings, _terms._depositRate, false );
        _debt    = addInterest( _debt, _terms._loanRate, true );
    }

    void BankAccount::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        io.value( _savings );
        io.value( _debt );
        (void)io.check( 0 <= _savings && 0 <= _debt );
    }
} // namespace sw
