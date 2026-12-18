#include "pch.h"

#include "Engine/UserSettings/UserSettingsHandlerRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/UserSettings/UserSettingsSchema.h"

namespace sw
{
    namespace
    {
        struct UserSettingsHandlerRegistryInternal
        {
            /** @brief 핸들러 묶음 등록자 사슬입니다(상수 초기화 — 정적 초기화 순서와 무관하다). */
            static SW_DEFINE_REGISTRATION_CHAIN( getRegistrarChain, UserSettingsHandlerSetRegistrar )
        };
    } // namespace
} // namespace sw

namespace sw
{
    UserSettingsHandlerSetRegistrar::UserSettingsHandlerSetRegistrar( const utf8* pName, RegisterFunction pRegister )
        : _pName{ pName }
        , _pRegister{ pRegister }
        , _pNext{ UserSettingsHandlerRegistryInternal::getRegistrarChain().pushFront( this ) }
    {
    }

    const UserSettingsHandlerSetRegistrar* UserSettingsHandlerSetRegistrar::getHead()
    {
        return UserSettingsHandlerRegistryInternal::getRegistrarChain().getHead();
    }

    void UserSettingsHandlerSetRegistrar::registerAll( UserSettingsHandlerRegistry& registry, vector<Subscription>& outListRegistration )
    {
        for ( const UserSettingsHandlerSetRegistrar* pRegistrar = getHead(); pRegistrar != nullptr; pRegistrar = pRegistrar->_pNext )
        {
            pRegistrar->_pRegister( registry, outListRegistration );
        }
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct UserSettingsHandlerRegistryInternal
        {
            /**
             * @brief 이름의 줄을 사본으로 돌려줍니다. 없으면 델리게이트가 비어 있는 줄입니다.
             * @details 부른 델리게이트가 등록 · 해제를 하면 벡터가 다시 할당되거나 뒤 줄이 당겨진다. 그래서 줄 주소를 내는 찾기는 두지 않고, 부르는 길은 모두 사본을 부른다.
             */
            template <typename TEntry>
            [[nodiscard]] static TEntry copyEntry( const vector<TEntry>& listEntry, const hashed_string& name )
            {
                const TEntry* pEntry = VectorUtil::findBy<&TEntry::_name>( listEntry, name );
                return pEntry != nullptr ? *pEntry : TEntry{};
            }

            /** @brief 구독 번호가 @p id 인 줄을 지웁니다. 지웠으면 true 입니다(바뀐 줄이면 번호가 달라 남는다). */
            template <typename TEntry>
            static bool eraseBySubscription( vector<TEntry>& inoutListEntry, uint64 id )
            {
                const optional<size_t> index = VectorUtil::findIndexBy<&TEntry::_subscriptionID>( inoutListEntry, id );
                if ( index.has_value() == false )
                    return false;
                inoutListEntry.erase( inoutListEntry.begin() + static_cast<ptrdiff_t>( *index ) );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    UserSettingsHandlerRegistry::UserSettingsHandlerRegistry()
        : _listHandler{}
        , _listProvider{}
        , _subscriptionIDAllocator{}
    {
    }

    template <typename TEntry>
    Subscription UserSettingsHandlerRegistry::registerEntry( vector<TEntry>& inoutList, TEntry entry )
    {
        const uint64 subscriptionID = _subscriptionIDAllocator.allocate();
        entry._subscriptionID       = subscriptionID;
        TEntry* pExisting           = VectorUtil::findBy<&TEntry::_name>( inoutList, entry._name );
        if ( pExisting != nullptr )
            *pExisting = std::move( entry ); // 같은 이름은 바꾼다 — 앞 구독은 번호가 달라 더 아무것도 떼지 않는다
        else
            inoutList.push_back( std::move( entry ) );
        return _subscriptions.issue( subscriptionID );
    }

    Subscription UserSettingsHandlerRegistry::registerHandler( const hashed_string& name, const UserSettingHandlerDelegate& handler, const UserSettingValueFilterDelegate& filter )
    {
        return registerEntry( _listHandler, HandlerEntry{ name, handler, filter } );
    }

    bool UserSettingsHandlerRegistry::hasHandler( const hashed_string& name ) const
    {
        return VectorUtil::containsBy<&HandlerEntry::_name>( _listHandler, name );
    }

    bool UserSettingsHandlerRegistry::invokeHandler( const hashed_string& name, const UserSettingApplyParams& context ) const
    {
        const HandlerEntry entry = UserSettingsHandlerRegistryInternal::copyEntry( _listHandler, name );
        return entry._handler.isBound() && entry._handler( context );
    }

    bool UserSettingsHandlerRegistry::canAcceptValue( const hashed_string& name, string_view value ) const
    {
        const HandlerEntry entry = UserSettingsHandlerRegistryInternal::copyEntry( _listHandler, name );
        return entry._filter.isBound() == false || entry._filter( value );
    }

    Subscription UserSettingsHandlerRegistry::registerOptionProvider( const hashed_string& name, const UserSettingOptionProviderDelegate& provider )
    {
        return registerEntry( _listProvider, ProviderEntry{ name, provider } );
    }

    void UserSettingsHandlerRegistry::releaseSubscription( uint64 id )
    {
        if ( UserSettingsHandlerRegistryInternal::eraseBySubscription( _listHandler, id ) == false )
            (void)UserSettingsHandlerRegistryInternal::eraseBySubscription( _listProvider, id );
    }

    bool UserSettingsHandlerRegistry::hasOptionProvider( const hashed_string& name ) const
    {
        return VectorUtil::containsBy<&ProviderEntry::_name>( _listProvider, name );
    }

    bool UserSettingsHandlerRegistry::collectChoices( const hashed_string& name, vector<UserSettingOption>& outListOption ) const
    {
        outListOption.clear();
        const ProviderEntry entry = UserSettingsHandlerRegistryInternal::copyEntry( _listProvider, name );
        if ( entry._provider.isBound() == false )
            return false;
        entry._provider( outListOption );
        return true;
    }

    void UserSettingsHandlerRegistry::clear()
    {
        _subscriptions.detachAll();
        _listHandler.clear();
        _listProvider.clear();
    }
} // namespace sw
