#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsHandlerRegistry.h"

#include "Core/Registry/RegistrationChain.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

namespace sw
{
    namespace
    {
        struct UserSettingsHandlerRegistryInternal
        {
            /** @brief 핸들러 묶음 등록자 사슬입니다(상수 초기화 — 정적 초기화 순서와 무관하다). */
            static SW_DEFINE_REGISTRATION_CHAIN( getAutoRegisterChain, UserSettingsHandlerSetAutoRegister )

                /**
                 * @brief 이름의 항목을 사본으로 돌려줍니다. 없으면 델리게이트가 비어 있는 항목입니다.
                 * @details 부른 델리게이트가 자기 등록을 풀면 목록이 그 항목을 지운다. 그래서 항목 주소를 내는 찾기는 두지 않고, 부르는 길은 모두 사본을 부른다.
                 */
                template <typename TEntry>
                [[nodiscard]] static TEntry copyEntry( const RegistrationList<TEntry>& entries, const hashed_string& name )
            {
                const TEntry* pEntry = entries.findByName( name.view() );
                return pEntry != nullptr ? *pEntry : TEntry{};
            }

            /** @brief 이어 붙은 등록자 목록의 머리입니다. */
            static const UserSettingsHandlerSetAutoRegister* getHead()
            {
                return UserSettingsHandlerRegistryInternal::getAutoRegisterChain().getHead();
            }
        };
    } // namespace

    UserSettingsHandlerSetAutoRegister::UserSettingsHandlerSetAutoRegister( const utf8* pName, RegisterFunction pRegister )
        : _pName{ pName }
        , _pRegister{ pRegister }
        , _pNext{ UserSettingsHandlerRegistryInternal::getAutoRegisterChain().pushFront( this ) }
    {
    }

    void UserSettingsHandlerSetAutoRegister::registerAll( UserSettingsHandlerRegistry& registry, vector<Subscription>& outListRegistration )
    {
        for ( const UserSettingsHandlerSetAutoRegister* pAutoRegister = UserSettingsHandlerRegistryInternal::getHead(); pAutoRegister != nullptr; pAutoRegister = pAutoRegister->_pNext )
        {
            pAutoRegister->_pRegister( registry, outListRegistration );
        }
    }

    UserSettingsHandlerRegistry::UserSettingsHandlerRegistry()
        : _handlers{ "UserSettingsHandlers", RegistrationOrder::Insertion, TextCase::IgnoreCase }
        , _providers{ "UserSettingsOptionProviders", RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
    }

    Subscription UserSettingsHandlerRegistry::registerHandler( const hashed_string& name, const UserSettingHandlerDelegate& handler, const UserSettingValueFilterDelegate& filter )
    {
        return _handlers.addOverride( make_unique<HandlerEntry>( HandlerEntry{ handler, filter } ), "User setting handler", name.view() );
    }

    bool UserSettingsHandlerRegistry::hasHandler( const hashed_string& name ) const
    {
        return _handlers.findByName( name.view() ) != nullptr;
    }

    bool UserSettingsHandlerRegistry::invokeHandler( const hashed_string& name, const UserSettingApplyParams& context ) const
    {
        const HandlerEntry entry = UserSettingsHandlerRegistryInternal::copyEntry( _handlers, name );
        return entry._handler.isBound() && entry._handler( context );
    }

    bool UserSettingsHandlerRegistry::canAcceptValue( const hashed_string& name, string_view value ) const
    {
        const HandlerEntry entry = UserSettingsHandlerRegistryInternal::copyEntry( _handlers, name );
        return entry._filter.isBound() == false || entry._filter( value );
    }

    Subscription UserSettingsHandlerRegistry::registerOptionProvider( const hashed_string& name, const UserSettingOptionProviderDelegate& provider )
    {
        return _providers.addOverride( make_unique<UserSettingOptionProviderDelegate>( provider ), "User setting option provider", name.view() );
    }

    bool UserSettingsHandlerRegistry::hasOptionProvider( const hashed_string& name ) const
    {
        return _providers.findByName( name.view() ) != nullptr;
    }

    bool UserSettingsHandlerRegistry::collectChoices( const hashed_string& name, vector<UserSettingOption>& outListChoice ) const
    {
        outListChoice.clear();
        const UserSettingOptionProviderDelegate provider = UserSettingsHandlerRegistryInternal::copyEntry( _providers, name );
        if ( provider.isBound() == false )
            return false;
        provider( outListChoice );
        return true;
    }

    void UserSettingsHandlerRegistry::clear()
    {
        _handlers.clear();
        _providers.clear();
    }
} // namespace sw
