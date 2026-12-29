#include "pch.h"

#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SignificanceSubsystem, FrameSystems,
                        SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure }, SceneFrameAccess::DataTypeSet{ SceneDataType::Transform } ) )

    SignificanceSubsystem::SignificanceSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listPolicy{}
        , _listSource{}
        , _listFrameSource{}
        , _listEntry{}
        , _listTierCount{}
        , _nextPolicyID{ 0 }
        , _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &SignificanceSubsystem::releasePolicy, this ) }
    {
    }

    Subscription SignificanceSubsystem::registerPolicy( const Policy& policy )
    {
        if ( findPolicy( policy._tag ) != nullptr )
        {
            SW_LOG_ERROR_ID( "Significance.PolicyRegisteredTwice", "Significance: tag '%#' already has a policy - the second one is ignored", policy._tag.c_str() );
            return Subscription{};
        }
        _listPolicy.push_back( Registration{ policy, ++_nextPolicyID } );
        return _subscriptionTarget.makeSubscription( _nextPolicyID );
    }

    const SignificanceSubsystem::Policy* SignificanceSubsystem::findPolicy( const hashed_string& tag ) const
    {
        for ( const Registration& registration : _listPolicy )
        {
            if ( registration._policy._tag == tag )
                return &registration._policy;
        }
        return nullptr;
    }

    void SignificanceSubsystem::releasePolicy( uint64 id )
    {
        VectorUtil::removeIf( _listPolicy, [id]( const Registration& registration )
        { return registration._id == id; } );
    }

    void SignificanceSubsystem::update( GameSeconds deltaTime )
    {
        const ComponentRegistry& registry = _manager.getComponentRegistry();
        const auto               listItem = registry.getAll<SignificanceComponent>();
        _listSource.clear();
        _listSource.swap( _listFrameSource ); // 한 번 쓴 프레임 원천은 남지 않는다
        if ( listItem.empty() )
            return;

        for ( const SignificanceSourceComponent* pSource : registry.getAll<SignificanceSourceComponent>() )
        {
            const SceneComponent* pRoot = pSource->getOwner().getPrimarySceneComponent();
            if ( pRoot != nullptr && pSource->isActiveInHierarchy() )
                _listSource.push_back( pRoot->getWorldPosition() );
        }

        _listEntry.clear();
        for ( SignificanceComponent* pComponent : listItem )
        {
            if ( pComponent->isActiveInHierarchy() == false )
                continue; // 풀에 쉬는 것은 단계의 수 제한을 차지하지 않는다
            Entry entry{};
            entry._pComponent = pComponent;
            entry._pPolicy    = findPolicy( pComponent->getTag() );
            entry._tagHash    = pComponent->getTag().getHash();
            // 정책 · 원천이 없거나 자리를 모르면 판단할 수 없으니 가장 중요하게 둔다
            const SceneComponent* pRoot  = pComponent->getOwner().getPrimarySceneComponent();
            const bool            bKnown = entry._pPolicy != nullptr && pRoot != nullptr;
            if ( bKnown && _listSource.empty() == false )
            {
                const float3 position = pRoot->getWorldPosition();
                float32      distance = ( _listSource[0] - position ).getLength();
                for ( const float3& source : _listSource )
                {
                    distance = MathUtil::min( distance, ( source - position ).getLength() );
                }
                float32 score = distance;
                if ( entry._pPolicy->_score.isBound() )
                    score = entry._pPolicy->_score( SignificanceScoreInput{ pComponent->getOwner(), distance } );
                // 그 자리를 지금 가진 것이 이력 구간만큼 앞선다 — 점수가 비슷한 둘이 수 제한 자리를 프레임마다 바꾸지 않는다
                entry._rank    = score - ( pComponent->hasScoreTier() ? entry._pPolicy->_table._hysteresis : 0.0f );
                entry._tier    = pComponent->updateScoreTier( score, entry._pPolicy->_table );
                entry._bScored = true;
            }
            else
            {
                pComponent->clearScore();
            }
            _listEntry.push_back( entry );
        }

        // 수 제한은 태그마다 점수가 작은 것부터 채운다. 같은 점수는 오브젝트 이름 해시로 갈라 서버 · 클라이언트 · 다시 연 씬에서 같다(id 는 해시까지 같을 때만)
        VectorUtil::sort( _listEntry, []( const Entry& left, const Entry& right )
        {
            if ( left._tagHash != right._tagHash )
                return left._tagHash < right._tagHash;
            if ( left._rank != right._rank )
                return left._rank < right._rank;
            const auto leftName  = left._pComponent->getOwner().getName().getHash();
            const auto rightName = right._pComponent->getOwner().getName().getHash();
            if ( leftName != rightName )
                return leftName < rightName;
            return left._pComponent->getComponentID() < right._pComponent->getComponentID();
        } );

        const SceneTimeClocks& clocks     = _manager.getTimeClocks();
        const uint64           frameIndex = _manager.getRunningUpdateCount();
        uint32                 tagHash    = 0;
        _listTierCount.clear();
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._tagHash != tagHash )
            {
                tagHash = entry._tagHash;
                _listTierCount.clear();
            }
            uint32 tier        = entry._tier;
            uint32 framePeriod = 1;
            bool   bSimplified = false;
            if ( entry._bScored )
            {
                const vector<SignificanceTier>& listTier = entry._pPolicy->_table._listTier;
                while ( tier + 1 < listTier.size() )
                {
                    const uint32 maxCount = listTier[tier]._maxCount;
                    const bool   bFull    = maxCount > 0 && tier < _listTierCount.size() && _listTierCount[tier] >= maxCount;
                    if ( bFull == false )
                        break;
                    ++tier;
                }
                while ( _listTierCount.size() <= tier )
                {
                    _listTierCount.push_back( 0 );
                }
                ++_listTierCount[tier];
                if ( tier < listTier.size() )
                    framePeriod = listTier[tier]._framePeriod;
                bSimplified = listTier.size() > 1 && tier + 1 >= listTier.size();
            }
            // 모으는 시간은 그 오브젝트의 시계다 — 틱에 넘기는 시간(`TickSchedule`)과 같은 축이어야 한다
            const uint16  clock   = entry._pComponent->getOwner().getTimeClock();
            const float32 seconds = clocks.computeStepDelta( clock, deltaTime ).count(); // 들지 않는 걸음은 0 — 차례가 없다
            entry._pComponent->advance( tier, framePeriod, bSimplified, Duration::fromSeconds( seconds ), frameIndex + clocks.getExtraStepCount( clock ) );
            if ( entry._pPolicy != nullptr && entry._pPolicy->_onAssigned.isBound() )
                entry._pPolicy->_onAssigned( *entry._pComponent );
        }
    }

    void SignificanceSubsystem::onSceneCleared()
    {
        // 정책은 건 쪽(게임 모드)의 구독이 푼다
        _listSource.clear();
        _listFrameSource.clear();
        _listEntry.clear();
        _listTierCount.clear();
    }
} // namespace sw
