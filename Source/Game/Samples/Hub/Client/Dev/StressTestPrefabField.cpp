#include "pch.h"

#include "Game/Samples/Hub/Client/Dev/StressTestPrefabField.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Content/GlobalAssetPath.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

namespace sw
{
    namespace
    {
        constexpr float32 kMaxPrefabSpacing = 1000.0f; ///< 간격의 상한(m) — 이보다 넓으면 한 화면에 둘이 서지 않는다
    } // namespace

    /**
     * @brief `-gv_stressTestPrefab=<guid:… 나 에셋 경로>`: 이 프리팹을 `-gv_stressTestPrefabCount` 개 격자로 세웁니다. 기믹 · 문 · 적처럼 골격 메시가 없는 것도 됩니다.
     * @details 캐릭터 전용 스위치(부품 · 블렌드 · 외형 교체)가 필요하면 `-gv_stressTestCharacterPrefab` 을 씁니다.
     */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalAssetPath, gv_stressTestPrefab, "", "격자로 세울 벤치 프리팹 (guid: 참조나 에셋 경로, 비우면 사용 안 함)" );

    /** @brief `-gv_stressTestPrefabCount=N`: 세울 프리팹 수입니다. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( int32, gv_stressTestPrefabCount, 0, "세울 벤치 프리팹 수 (0=사용 안 함)", 0, MathUtil::kMaxInt32 );

    /** @brief `-gv_stressTestPrefabSpacing=<m>`: 프리팹 사이의 간격입니다. 0 이면 벤치 데이터의 캐릭터 간격을 씁니다. */
    SW_TEST_GLOBAL_VARIABLE_RANGE( float32, gv_stressTestPrefabSpacing, 0.0f, "벤치 프리팹 간격 (m, 0=캐릭터 간격)", 0.0f, kMaxPrefabSpacing );

    StressTestPrefabField::StressTestPrefabField()
        : _prefabPath{}
        , _layout{}
        , _churnCursor{ 0 }
        , _listObject{}
    {
    }

    bool StressTestPrefabField::isRequested()
    {
        return gv_stressTestPrefabCount > 0 || gv_stressTestPrefab.isEmpty() == false;
    }

    bool StressTestPrefabField::spawn( GameObjectManager& objects, float32 defaultSpacing )
    {
        _prefabPath           = gv_stressTestPrefab.getPath();
        const uint32  count   = static_cast<uint32>( static_cast<int32>( gv_stressTestPrefabCount ) );
        const float32 spacing = gv_stressTestPrefabSpacing > 0.0f ? static_cast<float32>( gv_stressTestPrefabSpacing ) : defaultSpacing;
        if ( _prefabPath.empty() || count == 0 )
        {
            SW_LOG_ERROR_ID( "StressTestPrefabField.PrefabAndCountNeeded", "[Bench] -gv_stressTestPrefab 과 -gv_stressTestPrefabCount 는 함께 주어야 한다(프리팹 '%#', 개수 %#)", _prefabPath, count );
            return false;
        }
        const uint32 columns = MathUtil::roundToIntClamped<uint32>( MathUtil::ceil( MathUtil::sqrt( static_cast<float32>( count ) ) ) );
        _layout              = StressTestGridLayout::make( count, columns, spacing );
        _listObject.reserve( count );
        for ( uint32 index = 0; index < count; ++index )
        {
            const GameObjectHandle handle = spawnAt( objects, index );
            if ( handle.isValid() == false )
                return false; // 까닭은 spawnAt 이 남겼다 — 같은 오류를 N 번 되풀이하지 않는다
            _listObject.push_back( handle );
        }
        SW_LOG_INFO_ID( "StressTestPrefabField.PlacedPrefabs", "[Bench] 프리팹 '%#' %# 개를 %# 열로 세웠다", _prefabPath, count, _layout._columns );
        return true;
    }

    uint32 StressTestPrefabField::despawn( GameObjectManager* pObjects )
    {
        uint32 removedCount = 0;
        for ( const GameObjectHandle& handle : _listObject )
        {
            GameObject* pObject = pObjects != nullptr ? pObjects->resolveGameObject( handle ) : nullptr;
            if ( pObject == nullptr )
                continue;
            pObjects->destroyGameObject( pObject );
            ++removedCount;
        }
        _listObject.clear();
        _churnCursor = 0;
        return removedCount;
    }

    void StressTestPrefabField::churn( GameObjectManager& objects, uint32 churnCount )
    {
        const uint32 objectCount = static_cast<uint32>( _listObject.size() );
        for ( uint32 step = 0; step < MathUtil::min( churnCount, objectCount ); ++step )
        {
            const uint32 index = _churnCursor;
            _churnCursor       = ( _churnCursor + 1 ) % objectCount;
            objects.destroyGameObject( _listObject[index] );
            _listObject[index] = spawnAt( objects, index );
        }
    }

    GameObjectHandle StressTestPrefabField::spawnAt( GameObjectManager& objects, uint32 index ) const
    {
        StringBuilder<constant::buffer::kMax64> nameBuilder;
        nameBuilder.append( "StressTestPrefab_" ).append( index );
        GameObject*     pObject = PrefabCache::spawnInScene( objects, _prefabPath, SpawnLifetime::Persistent, nameBuilder.c_str() );
        SceneComponent* pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "StressTestPrefabField.PrefabNotPlaced", "[Bench] 프리팹 '%#' 을 세우지 못했다(경로 · 씬 컴포넌트)", _prefabPath );
            objects.destroyGameObject( pObject );
            return GameObjectHandle{};
        }
        pRoot->setLocalPosition( _layout.computePosition( index ) );
        return pObject->getHandle();
    }
} // namespace sw
