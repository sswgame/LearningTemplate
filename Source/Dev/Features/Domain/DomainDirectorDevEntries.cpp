#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Kits/Feature/World/Domain/Component/DomainDirectorComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct DomainDirectorDevEntries
     * @brief `DomainDirectorComponent` 의 개발 명령 · 감시 값입니다. 하는 일은 그 형식의 공개 함수에 있다.
     */
    REFLECT()
    struct DomainDirectorDevEntries final : DevEntryExtension<DomainDirectorDevEntries, DomainDirectorComponent>
    {
        REFLECT_BODY();

        [[nodiscard]] FUNCTION( DevCommand = "domain.declare", Tooltip = "Let an object declare a domain of the director's catalog" )
        bool declareByName( const hashed_string& casterName, const hashed_string& domainID ) { return getTarget().declareByName( casterName, domainID ); }
        [[nodiscard]] FUNCTION( DevCommand = "domain.close", Tooltip = "Close the deepest domain an object has declared" )
        bool closeByName( const hashed_string& casterName ) { return getTarget().closeByName( casterName ); }
        FUNCTION( Watch = "Domain.OpenCount", Tooltip = "Domains of the director that participants are in" )
        uint32 countOpenDomains() const { return getTarget().countOpenDomains(); }
        FUNCTION( Watch = "Domain.Depth", Tooltip = "Nesting depth of the domain the object named key is in (0 outside any domain)" )
        optional<int32> findDepth( const hashed_string& objectName ) const { return getTarget().findDepth( objectName ); }
    };
} // namespace sw

#include "DomainDirectorDevEntries.cpp.gen.inl"
