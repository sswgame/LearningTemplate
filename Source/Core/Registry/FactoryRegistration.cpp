#include "pch.h"

#include "Core/Registry/FactoryRegistration.h"

namespace sw
{
    namespace
    {
        struct FactoryRegistrationInternal
        {
            template <typename TList>
            static bool addTo( TList& list, FactoryRegistration* pNode )
            {
                const string_view        name   = pNode != nullptr && pNode->_pName != nullptr ? string_view{ pNode->_pName } : string_view{};
                const RegistrationResult result = list.addLogged( pNode, list.getListName(), name, pNode != nullptr ? pNode->_order : 0 );
                return result == RegistrationResult::Added || result == RegistrationResult::AlreadyPresent;
            }
        };
    } // namespace

    bool FactoryRegistration::addTo( List& list, FactoryRegistration* pNode )
    {
        return FactoryRegistrationInternal::addTo( list, pNode );
    }

    bool FactoryRegistration::addTo( FatalList& list, FactoryRegistration* pNode )
    {
        return FactoryRegistrationInternal::addTo( list, pNode );
    }
} // namespace sw
