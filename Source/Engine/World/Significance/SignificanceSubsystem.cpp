#include "pch.h"

#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SignificanceSubsystem, FrameSystems,
                        SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure }, SceneDataKindSet{ SceneDataKind::Transform } ) )

    SignificanceSubsystem::SignificanceSubsystem( GameObjectManager& manager )
        : _manager{ manager }
        , _listSource{}
        , _listEntry{}
        , _listTierCount{}
    {
    }

    void SignificanceSubsystem::update( GameSeconds deltaTime )
    {
        const ComponentRegistry& registry = _manager.getComponentRegistry();
        const auto               listItem = registry.getAll<SignificanceComponent>();
        if ( listItem.empty() )
            return;

        _listSource.clear();
        for ( const SignificanceSourceComponent* pSource : registry.getAll<SignificanceSourceComponent>() )
        {
            const SceneComponent* pRoot = pSource->getOwner().getPrimarySceneComponent();
            if ( pRoot != nullptr && pSource->isActiveInHierarchy() )
                _listSource.push_back( pRoot->getWorldPosition() );
        }

        _listEntry.clear();
        for ( SignificanceComponent* pComponent : listItem )
        {
            // 원천이 없거나 자리를 모르면 판단할 수 없으니 가장 중요하게 둔다
            const SceneComponent* pRoot    = pComponent->getOwner().getPrimarySceneComponent();
            float32               distance = 0.0f;
            uint32                tier     = 0;
            if ( pRoot != nullptr && _listSource.empty() == false )
            {
                const float3 position = pRoot->getWorldPosition();
                distance              = ( _listSource[0] - position ).getLength();
                for ( const float3& source : _listSource )
                {
                    distance = MathUtil::min( distance, ( source - position ).getLength() );
                }
                tier = pComponent->updateDistanceTier( distance );
            }
            _listEntry.push_back( Entry{ pComponent, distance, pComponent->getTag().getHash(), tier } );
        }

        // 수 제한은 태그마다 가까운 것부터 채운다. 같은 거리는 컴포넌트 id 로 갈라 실행마다 같다
        VectorUtil::sort( _listEntry, []( const Entry& left, const Entry& right )
        {
            if ( left._tagHash != right._tagHash )
                return left._tagHash < right._tagHash;
            if ( left._distance != right._distance )
                return left._distance < right._distance;
            return left._pComponent->getComponentID() < right._pComponent->getComponentID();
        } );

        uint32 tagHash = 0;
        _listTierCount.clear();
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._tagHash != tagHash )
            {
                tagHash = entry._tagHash;
                _listTierCount.clear();
            }
            const vector<SignificanceTier>& listTier = entry._pComponent->getTable()._listTier;
            uint32                          tier     = entry._tier;
            // 원천이 없으면 점수가 없으니 수 제한도 걸지 않는다
            while ( _listSource.empty() == false && tier + 1 < listTier.size() )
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
            entry._pComponent->advance( tier, Duration::fromSeconds( deltaTime.count() ) );
        }
    }

    void SignificanceSubsystem::onSceneCleared()
    {
        _listSource.clear();
        _listEntry.clear();
        _listTierCount.clear();
    }
} // namespace sw
