#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Duration.h"
#include "Core/Container/string.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySaveState.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"

#include <algorithm>

/**
 * @file AbilitySystemComponentSave.cpp
 * @brief 어빌리티 컴포넌트의 런타임 상태를 상태 스냅샷(세이브 · 핫 리로드)에 싣고 되돌리는 일을 구현합니다.
 * @details 파일 나눔은 `AbilitySystemComponent.cpp` 머리말을 본다.
 */

namespace sw
{
    namespace
    {
        /** @brief 어트리뷰트를 바꾸는 이펙트 · 어빌리티 세트를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 빠뜨린 게임만 불러오기로 회복된다). */
        const StatefulComponentRegistrar<AbilitySystemComponent> s_abilitySystemComponentStateRegistration{ "AbilitySystemComponent" };

        struct AbilityComponentSaveInternal
        {
            /** @brief 태그 하나와 그 개수입니다(이펙트 밖 몫을 셀 때). */
            struct TagCount
            {
                TagID _tag{};
                int32 _count{ 0 };
            };

            static TagCount* findTagCount( vector<TagCount>& listCount, TagID tag )
            {
                for ( TagCount& entry : listCount )
                {
                    if ( entry._tag == tag )
                        return &entry;
                }
                return nullptr;
            }

            static void subtractTags( vector<TagCount>& listCount, const TagContainer& tags )
            {
                for ( const TagID& tag : tags.getTags() )
                {
                    if ( TagCount* pEntry = findTagCount( listCount, tag ) )
                        --pEntry->_count;
                }
            }

            /** @brief 상태를 적용하기 전의 current 하나입니다 — 적용 뒤 바뀐 것만 알린다. */
            struct PreviousValue
            {
                AttributeSet* _pSet{ nullptr };
                hashed_string _attribute{};
                float32       _value{ 0.0f };
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    void SavedAttributeValue::collectSorted( const unordered_map<hashed_string, float32>& mapValue, vector<SavedAttributeValue>& outListValue )
    {
        outListValue.clear();
        for ( const auto& [name, value] : mapValue )
        {
            outListValue.push_back( SavedAttributeValue{ name, value } );
        }
        VectorUtil::sort( outListValue, []( const SavedAttributeValue& lhs, const SavedAttributeValue& rhs )
        { return lhs._attribute.view() < rhs._attribute.view(); } );
    }

    void AbilitySystemComponent::serializeState( StateIO& io )
    {
        AbilitySaveState state;
        if ( io.isWriting() )
            captureSaveState( state );
        io.value( state );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        if ( applySaveState( state ) == false )
            io.fail();
    }

    void AbilitySystemComponent::captureSaveState( AbilitySaveState& outState ) const
    {
        outState._time = _time;
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                const AttributeData* pData = pAttributeSet->findAttribute( name );
                if ( pData != nullptr )
                    outState._listBaseValue.push_back( SavedAttributeValue{ name, pData->_baseValue } );
            }
        }

        vector<AbilityComponentSaveInternal::TagCount> listTagCount;
        for ( const TagID& tag : _ownedTagCounts.getTags().getTags() )
        {
            listTagCount.push_back( AbilityComponentSaveInternal::TagCount{ tag, _ownedTagCounts.getCount( tag ) } );
        }

        for ( const unique_ptr<ActiveGameplayEffect>& pActiveEffect : _activeEffects )
        {
            const ActiveGameplayEffect& activeEffect = *pActiveEffect;
            if ( activeEffect._bPendingRemove == SW_TRUE )
                continue;
            if ( activeEffect._bInhibited == SW_FALSE )
                AbilityComponentSaveInternal::subtractTags( listTagCount, activeEffect._grantedTags ); // 다시 걸 때 붙는다
            const AbilityEffectSpec& spec = activeEffect._spec;
            if ( spec._context._bTransientOwner == SW_TRUE )
                continue;
            if ( spec._pDef->_id.empty() )
            {
                // 카탈로그 밖(코드)에서 만든 정의는 다른 실행에서 다시 찾을 길이 없다 — 이펙트는 카탈로그 id 로만 싣는다.
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectWithoutID", "Ability state of '%#': an active effect has no catalog id and is not saved", getOwner() != nullptr ? getOwner()->getName().c_str() : "?" );
                continue;
            }
            SavedAbilityEffect saved;
            saved._effectID        = spec._pDef->_id;
            saved._sourceName      = spec._context._sourceName;
            saved._level           = spec._level;
            saved._stackCount      = activeEffect._stackCount;
            saved._durationSeconds = activeEffect._durationSeconds;
            saved._remainingTime   = activeEffect._remaining._remaining;
            saved._periodTimer     = activeEffect._periodTimer;
            saved._startTime       = activeEffect._startTime;
            SavedAttributeValue::collectSorted( spec._mapSetByCaller, saved._listSetByCaller );
            SavedAttributeValue::collectSorted( spec._mapSourceAttribute, saved._listSourceAttribute );
            for ( const TagID& tag : spec._dynamicGrantedTags.getTags() )
            {
                saved._listDynamicGrantedTag.push_back( string( tag.getString() ) );
            }
            saved._listModifier = activeEffect._listEvaluatedModifier;
            outState._listEffect.push_back( std::move( saved ) );
        }

        // 실행 중 어빌리티는 진행과 함께 싣고, 그 발동이 붙인 태그는 이펙트 밖 몫에서 뺀다 — 다시 세운 발동이 붙인다.
        for ( const unique_ptr<AbilitySpec>& pSpec : _abilitySpecs )
        {
            if ( pSpec->_bPendingRemove == SW_TRUE || pSpec->_pAbility->isActive() == false )
                continue;
            Ability& ability = *pSpec->_pAbility;
            AbilityComponentSaveInternal::subtractTags( listTagCount, ability.getDef()._activationOwnedTags );
            if ( ability.getDef()._id.empty() )
            {
                // 다시 세울 때 부여된 어빌리티를 id 로 찾는다 — 카탈로그 밖(코드)에서 id 없이 준 어빌리티는 싣지 못한다.
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityWithoutID", "Ability state of '%#': a running ability has no id and is not saved", getOwner() != nullptr ? getOwner()->getName().c_str() : "?" );
                continue;
            }
            SavedActiveAbility saved;
            saved._abilityID     = ability.getDef()._id;
            saved._bInputPressed = ability.isInputPressed() ? SW_TRUE : SW_FALSE;
            ability.captureActivation( saved._activationBytes );
            outState._listActiveAbility.push_back( std::move( saved ) );
        }
        for ( const AbilityComponentSaveInternal::TagCount& entry : listTagCount )
        {
            if ( entry._count > 0 )
                outState._listLooseTag.push_back( SavedAbilityTag{ string( entry._tag.getString() ), entry._count } );
        }
    }

    bool AbilitySystemComponent::applySaveState( const AbilitySaveState& state )
    {
        const hashed_string ownerName = getOwner() != nullptr ? getOwner()->getName() : hashed_string{ "?" };

        // 1) 맞추기 — 아무것도 바꾸기 전에 끝낸다. 세이브의 값을 받을 자리가 없으면 조용히 건너뛰지 않고 통째로 거절한다.
        for ( const SavedAttributeValue& saved : state._listBaseValue )
        {
            if ( findAttributeSetFor( saved._attribute ) == nullptr )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAttributeMissing", "Ability state of '%#': the save has attribute '%#' but no attribute set here defines it - refused", ownerName.c_str(), saved._attribute.c_str() );
                return false;
            }
        }
        const AbilityCatalog* pCatalog = findCatalog();
        if ( state._listEffect.empty() == false && pCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectsNoCatalog", "Ability state of '%#': the save has active effects but there is no AbilityCatalog - refused", ownerName.c_str() );
            return false;
        }
        vector<shared_ptr<const AbilityEffectDef>> listDef;
        listDef.reserve( state._listEffect.size() );
        for ( const SavedAbilityEffect& saved : state._listEffect )
        {
            shared_ptr<const AbilityEffectDef> pDef = pCatalog->findEffect( saved._effectID );
            if ( pDef == nullptr || pDef->_durationPolicy == EffectDurationPolicy::Instant )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectUnknown", "Ability state of '%#': saved effect '%#' is not a duration or infinite effect in the catalog - refused", ownerName.c_str(), saved._effectID.c_str() );
                return false;
            }
            // 주기 타이머는 갱신 루프가 다음 실행까지 자르는 값이다. 주기보다 크면 실행이 늦어지고, 음수면(칸 하한이 막는다) 한 틱에 주기를 끝없이 돈다.
            const float32 period        = pDef->_periodSeconds.toSecondsFloat32();
            const bool    bPeriodBroken = pDef->isPeriodic() && saved._periodTimer > period + MathUtil::kLooseEpsilon;
            if ( bPeriodBroken || saved._remainingTime > saved._durationSeconds.toSecondsFloat32() + MathUtil::kLooseEpsilon )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedEffectTimerOutOfRange", "Ability state of '%#': saved effect '%#' has period timer %# (period %#) or remaining %# (duration %#) out of range - refused",
                                 ownerName.c_str(), saved._effectID.c_str(), saved._periodTimer, period, saved._remainingTime, saved._durationSeconds.toSecondsFloat32() );
                return false;
            }
            listDef.push_back( std::move( pDef ) );
        }
        for ( const SavedActiveAbility& saved : state._listActiveAbility )
        {
            if ( findAbilitySpecHandle( saved._abilityID ).isValid() == false )
            {
                SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityNotGranted", "Ability state of '%#': running ability '%#' is not granted here - refused", ownerName.c_str(), saved._abilityID.c_str() );
                return false;
            }
        }
        // 태그 이름도 쓰기 전에 푼다 — 선언되지 않은 이름이면 상태를 반쯤 바꾸기 전에 거절한다.
        vector<AbilityComponentSaveInternal::TagCount> listTarget;
        for ( const SavedAbilityTag& saved : state._listLooseTag )
        {
            const expected<TagID> tag = TagRegistry::resolve( saved._tag, ownerName.c_str() );
            if ( tag.has_value() == false )
                return false;
            listTarget.push_back( AbilityComponentSaveInternal::TagCount{ *tag, saved._count } );
        }
        vector<vector<TagID>> listDynamicTag( state._listEffect.size() );
        for ( size_t savedIndex = 0; savedIndex < state._listEffect.size(); ++savedIndex )
        {
            for ( const string& tagText : state._listEffect[savedIndex]._listDynamicGrantedTag )
            {
                const expected<TagID> tag = TagRegistry::resolve( tagText, ownerName.c_str() );
                if ( tag.has_value() == false )
                    return false;
                listDynamicTag[savedIndex].push_back( *tag );
            }
        }

        // 2) 쓰기 — 실행 중 어빌리티를 끝내고(그 태그가 빠진다), 지금 이펙트를 뗀 뒤 태그 · base · 이펙트를 훅 없이 쓴다.
        cancelAllAbilities();
        vector<AbilityComponentSaveInternal::PreviousValue> listPrevious;
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                const AttributeData* pData = pAttributeSet->findAttribute( name );
                if ( pData != nullptr )
                    listPrevious.push_back( AbilityComponentSaveInternal::PreviousValue{ pAttributeSet.get(), name, pData->_currentValue } );
            }
        }

        _bRestoringState = SW_TRUE;
        {
            const ScopedListLock lock{ *this };
            const size_t         effectCount = _activeEffects.size();
            for ( size_t effectIndex = 0; effectIndex < effectCount; ++effectIndex )
            {
                // 해제 큐 · 알림을 낸다 — 버프 아이콘 · 걸린 동안의 연출이 지금 상태를 따라가야 한다.
                removeActiveEffectInternal( *_activeEffects[effectIndex], AbilityEffectLogKind::RemovedExplicitly );
            }

            // 이제 가진 태그는 이펙트 밖 몫뿐이다 — 세이브의 개수로 맞춘다(세트의 태그도 세이브에 들어 있어 두 번 붙지 않는다).
            vector<TagID> listOwned = _ownedTagCounts.getTags().getTags(); // 고치는 동안 목록이 바뀌므로 사본으로 돈다
            for ( const TagID& tag : listOwned )
            {
                if ( AbilityComponentSaveInternal::findTagCount( listTarget, tag ) == nullptr )
                    _ownedTagCounts.updateCount( tag, -_ownedTagCounts.getCount( tag ) );
            }
            for ( const AbilityComponentSaveInternal::TagCount& target : listTarget )
            {
                const int32 delta = target._count - _ownedTagCounts.getCount( target._tag );
                if ( delta != 0 )
                    _ownedTagCounts.updateCount( target._tag, delta );
            }

            for ( const SavedAttributeValue& saved : state._listBaseValue )
            {
                findAttributeDataMutable( saved._attribute, nullptr )->_baseValue = saved._value; // 1) 에서 있음을 봤다
            }
            _time = state._time;

            for ( size_t savedIndex = 0; savedIndex < state._listEffect.size(); ++savedIndex )
            {
                const SavedAbilityEffect&        saved      = state._listEffect[savedIndex];
                const AbilityEffectDef&          def        = *listDef[savedIndex];
                unique_ptr<ActiveGameplayEffect> pNewEffect = make_unique<ActiveGameplayEffect>();
                pNewEffect->_handle                         = ActiveEffectHandle{ _handleIDAllocator.allocate() };
                pNewEffect->_spec._pDef                     = listDef[savedIndex];
                pNewEffect->_spec._level                    = saved._level;
                pNewEffect->_spec._context._sourceName      = saved._sourceName;
                for ( const SavedAttributeValue& value : saved._listSetByCaller )
                {
                    pNewEffect->_spec._mapSetByCaller.insert_or_assign( value._attribute, value._value );
                }
                for ( const SavedAttributeValue& value : saved._listSourceAttribute )
                {
                    pNewEffect->_spec._mapSourceAttribute.insert_or_assign( value._attribute, value._value );
                }
                pNewEffect->_grantedTags = def._grantedTags;
                for ( const TagID& tag : listDynamicTag[savedIndex] )
                {
                    pNewEffect->_spec._dynamicGrantedTags.addTag( tag );
                    pNewEffect->_grantedTags.addTag( tag );
                }
                pNewEffect->_listEvaluatedModifier.insert( pNewEffect->_listEvaluatedModifier.end(), saved._listModifier.begin(), saved._listModifier.end() );
                pNewEffect->_durationSeconds      = saved._durationSeconds;
                pNewEffect->_remaining._remaining = saved._remainingTime; // 초를 Duration 으로 돌리면 ns 반올림이 생겨 저장 → 읽기 → 저장 바이트가 달라진다(상태 코덱과 같이 칸을 그대로 옮긴다)
                pNewEffect->_periodTimer          = saved._periodTimer;
                pNewEffect->_startTime            = saved._startTime;
                pNewEffect->_stackCount           = saved._stackCount;
                // 걸린 동안의 조건이 있는 이펙트는 멈춘 채 넣고 아래 `refreshOngoingTagRequirements` 가 모든 태그가 선 뒤에 붙인다.
                pNewEffect->_bInhibited = def._ongoingRequiredTags.getTagCount() > 0 ? SW_TRUE : SW_FALSE;

                ActiveGameplayEffect* pActiveEffect = pNewEffect.get();
                _activeEffects.add( std::move( pNewEffect ) );
                refreshTickEnabled();
                if ( pActiveEffect->_bInhibited == SW_FALSE )
                    addActiveEffectGrants( *pActiveEffect );
                dispatchCues( pActiveEffect->_spec, AbilityPresentationPhase::Added, static_cast<float32>( pActiveEffect->_stackCount ) );
                _effectAppliedMulticast.broadcast( *pActiveEffect );
            }
            refreshOngoingTagRequirements();

            // 실행 중이던 어빌리티를 같은 단계로 다시 세운다. 이펙트 · 태그가 다 선 뒤라 발동이 보는 상태가 기록과 같다.
            for ( const SavedActiveAbility& saved : state._listActiveAbility )
            {
                Ability* pAbility = findAbility( findAbilitySpecHandle( saved._abilityID ) ); // 1) 에서 있음을 봤다
                // 바꾸기를 시작한 뒤라 통째로 거절하지 못한다. 못 이은 어빌리티만 끝낸 채 두고 알린다(다음 틱이 기록과 갈릴 수 있다).
                const bool bResumed = pAbility->resumeActivation( saved._bInputPressed == SW_TRUE, saved._activationBytes );
                if ( bResumed == false )
                    SW_LOG_ERROR_ID( "AbilitySystemComponent.SavedAbilityNotResumed", "Ability state of '%#': running ability '%#' did not resume at its saved stage - ended", ownerName.c_str(), saved._abilityID.c_str() );
            }
        }

        // 3) 한 번에 집계 · 클램프 — 먼저 모든 current 를 훅 없이 세운 뒤(체력 클램프가 읽는 최대 체력이 버프 · 레벨 업을 반영한다) base 와 current 를 훅으로 자른다.
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                AttributeData* pData = pAttributeSet->findAttributeMutable( name );
                pData->_currentValue = computeAggregatedValue( name, pData->_baseValue );
            }
        }
        for ( const unique_ptr<AttributeSet>& pAttributeSet : _listAttributeSet )
        {
            for ( const hashed_string& name : pAttributeSet->getAttributeNames() )
            {
                AttributeData* pData   = pAttributeSet->findAttributeMutable( name );
                float32        newBase = pData->_baseValue;
                pAttributeSet->preAttributeBaseChange( name, newBase );
                pData->_baseValue = newBase;
                float32 newValue  = computeAggregatedValue( name, newBase );
                pAttributeSet->preAttributeChange( name, newValue );
                pData->_currentValue = newValue;
            }
        }
        // 알림은 값이 다 선 뒤에 낸다. 훅이 다시 쓰는 값(최대 체력이 줄어 체력을 다시 씀)은 이미 맞아 집계를 미뤄도 잃는 것이 없다.
        for ( const AbilityComponentSaveInternal::PreviousValue& previous : listPrevious )
        {
            const AttributeData* pData = previous._pSet->findAttribute( previous._attribute );
            if ( pData->_currentValue != previous._value )
                notifyAttributeChanged( *previous._pSet, previous._attribute, previous._value, pData->_currentValue );
        }
        _bRestoringState = SW_FALSE;

        refreshOngoingTagRequirements();
        IHealthSource::notifyHealthChanged( _healthSourcePort, getOwner(), true );
        return true;
    }
} // namespace sw
