#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/World/Domain/Component/DomainDirectorComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kDomainDirectorField{};
        template <>
        constexpr PrivateField<&DomainDirectorComponent::_tree> kDomainDirectorField<struct Tree>{};
    } // namespace

    /**
     * @struct DomainDirectorDevEntries
     * @brief `DomainDirectorComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct DomainDirectorDevEntries final : DevEntryExtension<DomainDirectorDevEntries, DomainDirectorComponent>
    {
        REFLECT_BODY();

        [[nodiscard]] FUNCTION( DevCommand = "domain.declare", Tooltip = "Let an object declare a domain of the director's catalog" )
        bool declareByName( const hashed_string& casterName, const hashed_string& domainID )
        {
            const GameObject* const pCaster = findObject( casterName );
            return pCaster != nullptr && ReflectedMethod<bool( const GameObject&, const hashed_string& )>::call( getTarget(), "declareDomain", *pCaster, domainID );
        }
        /** @brief @p casterName 이 연 가장 깊은 영역을 닫습니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "domain.close", Tooltip = "Close the deepest domain an object has declared" )
        bool closeByName( const hashed_string& casterName )
        {
            const GameObject* const pCaster = findObject( casterName );
            const uint32            serial  = pCaster != nullptr ? getTree().findByCaster( pCaster->getHandle() ) : 0;
            if ( serial == 0 )
                return false;
            ReflectedMethod<void( GameObjectManager&, uint32 )>::call( getTarget(), "close", *getTarget().findMutableManager(), serial );
            return true;
        }
        /** @brief 참가자가 든 영역 수입니다(여는 중은 빼고). */
        FUNCTION( Watch = "Domain.OpenCount", Tooltip = "Domains of the director that participants are in" )
        uint32 countOpenDomains() const
        {
            uint32 count = 0;
            for ( const DomainState& domain : getTree().getDomains() )
            {
                count += domain._phase == DomainPhase::Open ? 1u : 0u;
            }
            return count;
        }
        /** @brief @p objectName 이 든 가장 깊은 영역의 깊이입니다(바탕 세계 0). 없는 오브젝트면 값이 없습니다. */
        FUNCTION( Watch = "Domain.Depth", Tooltip = "Nesting depth of the domain the object named key is in (0 outside any domain)" )
        optional<int32> findDepth( const hashed_string& objectName ) const
        {
            const GameObject* const pObject = findObject( objectName );
            if ( pObject == nullptr )
                return nullopt;
            return getTree().computeDepth( getTree().findHolder( pObject->getHandle() ) );
        }

    private:
        const DomainTree& getTree() const { return kDomainDirectorField<Tree>.read( getTarget() ); }
        const GameObject* findObject( const hashed_string& name ) const
        {
            const GameObjectManager* const pManager = getTarget().findManager();
            return pManager != nullptr ? pManager->findGameObjectByName( name ) : nullptr;
        }
    };
} // namespace sw

#include "DomainDirectorDevEntries.cpp.gen.inl"
