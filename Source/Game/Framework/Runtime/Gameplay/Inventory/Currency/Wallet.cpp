#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    // 지갑을 칸으로 든 형식(키트 · 샘플)의 상태 읽기도 같은 뒤처리를 받게 형식에 단다.
    SW_SERIALIZE_POST_READ( sw::Wallet, Wallet, &sw::Wallet::finishStateRead );

    bool Wallet::add( const hashed_string& currency, int64 amount )
    {
        if ( amount <= 0 )
            return false; // 줄 것이 없다 — 0 인 보상을 그대로 넘기는 부르는 쪽이 많아 알리지 않는다
        if ( currency.empty() )
        {
            // 줄 돈은 있는데 통화가 비었다. 부르는 쪽 대부분이 반환값을 보지 않아, 여기서 알리지 않으면 그 지급이 말없이 사라진다.
            SW_LOG_ERROR_ID( "Wallet.NoCurrency", "지갑에 %# 을 더하려 했지만 통화 이름이 비어 그 지급을 버린다 - 보상 · 가격 데이터의 통화 칸을 본다", amount );
            return false;
        }
        WalletBalance& balance = getOrCreateBalance( currency );
        if ( balance._amount > MathUtil::kMaxInt64 - amount ) // int64 넘침은 정의되지 않은 동작이다 — 잔액을 바꾸지 않고 알린다
        {
            SW_LOG_ERROR_ID( "Wallet.BalanceOverflow", "wallet refused to add %# %# - the balance %# would overflow", amount, currency.c_str(), balance._amount );
            return false;
        }
        balance._amount += amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, amount, balance._amount } );
        return true;
    }

    bool Wallet::trySpend( const hashed_string& currency, int64 amount )
    {
        if ( amount < 0 || currency.empty() )
            return false;
        if ( amount == 0 )
            return true;
        if ( canAfford( currency, amount ) == false )
            return false;
        WalletBalance& balance = getOrCreateBalance( currency );
        balance._amount -= amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, -amount, balance._amount } );
        return true;
    }

    bool Wallet::charge( const hashed_string& currency, int64 amount )
    {
        if ( amount <= 0 || currency.empty() )
            return false;
        WalletBalance& balance = getOrCreateBalance( currency );
        if ( balance._amount < MathUtil::kMinInt64 + amount )
        {
            SW_LOG_ERROR_ID( "Wallet.BalanceOverflow", "wallet refused to charge %# %# - the balance %# would overflow", amount, currency.c_str(), balance._amount );
            return false;
        }
        balance._amount -= amount;
        ++_revision;
        _eventBuffer.push( WalletEvent{ currency, -amount, balance._amount } );
        return true;
    }

    void Wallet::setBalance( const hashed_string& currency, int64 amount )
    {
        if ( currency.empty() )
            return;
        getOrCreateBalance( currency )._amount = MathUtil::max<int64>( 0, amount );
        ++_revision;
    }

    void Wallet::clear()
    {
        _listBalance.clear();
        _eventBuffer.clear();
        ++_revision;
    }

    void Wallet::pollEvents( vector<WalletEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    void Wallet::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void Wallet::validateRead( ValidationContext& context ) const
    {
        if ( ContainerUtil::containsIf( _listBalance, []( const WalletBalance& balance )
        { return balance._currency.empty(); } ) )
            context.addError( "wallet holds a currency without a name" );
        // 잔액을 읽고 바꾸는 길은 같은 이름의 첫 칸만 본다 — 뒤 칸은 화면 · 세이브에만 남는 둘째 잔액이 된다.
        if ( VectorUtil::findDuplicateBy<&WalletBalance::_currency>( _listBalance ) != nullptr )
            context.addError( "wallet holds the same currency twice" );
    }

    void Wallet::finishStateRead()
    {
        _eventBuffer.clear();
        ++_revision;
    }

    bool Wallet::canAdd( const hashed_string& currency, int64 amount ) const
    {
        return getBalance( currency ) <= MathUtil::kMaxInt64 - amount;
    }

    int64 Wallet::getBalance( const hashed_string& currency ) const
    {
        const WalletBalance* pBalance = VectorUtil::findBy<&WalletBalance::_currency>( _listBalance, currency );
        return pBalance != nullptr ? pBalance->_amount : 0;
    }

    WalletBalance& Wallet::getOrCreateBalance( const hashed_string& currency )
    {
        WalletBalance* pBalance = VectorUtil::findBy<&WalletBalance::_currency>( _listBalance, currency );
        if ( pBalance != nullptr )
            return *pBalance;
        _listBalance.push_back( WalletBalance{ currency, 0 } );
        return _listBalance.back();
    }
} // namespace sw
