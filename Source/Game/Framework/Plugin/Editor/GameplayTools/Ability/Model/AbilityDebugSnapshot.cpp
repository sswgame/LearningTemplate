#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Ability/Model/AbilityDebugSnapshot.h"

#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAbilityDebugSnapshotField{};
        template <>
        constexpr PrivateField<&AbilitySystemComponent::_time> kAbilityDebugSnapshotField<struct Time>{};
    } // namespace

    void AbilityDebugSnapshot::clear()
    {
        _listAttribute.clear();
        _listEffect.clear();
        _listTag.clear();
        _listAbility.clear();
        _listLog.clear();
        _time = 0.0f;
    }

    void AbilityDebugSnapshot::collect( const AbilitySystemComponent& abilitySystem, AbilityDebugSnapshot& outSnapshot )
    {
        outSnapshot.clear();
        outSnapshot._time = kAbilityDebugSnapshotField<Time>.read( abilitySystem );

        for ( const unique_ptr<AttributeSet>& pSet : abilitySystem.attributes().getSets() )
        {
            if ( pSet == nullptr )
                continue;
            for ( const hashed_string& name : pSet->getAttributeNames() )
            {
                const AttributeData* pData = pSet->findAttribute( name );
                if ( pData == nullptr )
                    continue;
                AttributeRow row;
                row._name         = name.c_str();
                row._baseValue    = pData->_baseValue;
                row._currentValue = pData->_currentValue;
                outSnapshot._listAttribute.push_back( std::move( row ) );
            }
        }

        for ( const unique_ptr<ActiveEffect>& pEffect : abilitySystem.effects().getList() )
        {
            if ( pEffect == nullptr || pEffect->_bPendingRemove != SW_FALSE )
                continue;
            EffectRow row;
            row._name          = pEffect->_spec._pDef != nullptr ? pEffect->_spec._pDef->_id.c_str() : "(no definition)";
            row._bInfinite     = pEffect->_duration <= Duration::zero();
            row._remainingTime = row._bInfinite ? 0.0f : pEffect->_remaining.getRemaining();
            row._stackCount    = pEffect->_stackCount;
            row._source        = pEffect->_spec._context._sourceName.c_str();
            outSnapshot._listEffect.push_back( std::move( row ) );
        }

        for ( const TagID& tag : abilitySystem.getOwnedTagCounts().getTags().getTags() )
        {
            TagRow      row;
            const utf8* pName = tag.getString();
            row._tag          = pName != nullptr ? pName : "(unnamed)";
            row._count        = abilitySystem.getOwnedTagCounts().getCount( tag );
            outSnapshot._listTag.push_back( std::move( row ) );
        }

        vector<AbilitySpecHandle> listHandle;
        abilitySystem.abilities().collectHandles( listHandle );
        for ( const AbilitySpecHandle& handle : listHandle )
        {
            const Ability* pAbility = abilitySystem.abilities().findAbility( handle );
            if ( pAbility == nullptr )
                continue;
            AbilityRow           row;
            const hashed_string& id = pAbility->getDef()._id;
            row._name               = id.empty() ? "(unnamed)" : id.c_str();
            row._bActive            = pAbility->isActive();
            row._cooldownRemaining  = pAbility->getCooldownRemaining();
            outSnapshot._listAbility.push_back( std::move( row ) );
        }

        vector<AbilitySystemComponent::EffectLog::Entry> listLog;
        abilitySystem.effectLog().collect( listLog );
        for ( auto it = listLog.rbegin(); it != listLog.rend(); ++it )
        {
            LogRow row;
            row._event     = EnumNameCache::getEnumName( it->_type );
            row._effect    = it->_effectID.c_str();
            row._source    = it->_sourceName.c_str();
            row._time      = it->_time;
            row._bRejected = it->_type == AbilityEffectLogType::RejectedMissingTag || it->_type == AbilityEffectLogType::RejectedBlockedTag;
            outSnapshot._listLog.push_back( std::move( row ) );
        }
    }
} // namespace sw::editor
