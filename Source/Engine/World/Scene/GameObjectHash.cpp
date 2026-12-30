#include "pch.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct GameObjectHashInternal
        {
            /** @brief 오브젝트 하나의 해시입니다 — 이름 · 활성, 그리고 컴포넌트마다(소유 순서, 파생 컴포넌트 빼고) `Component::hashCombineState` 가 접은 상태. */
            static uint64 hashObject( const GameObject& object )
            {
                Hasher builder;
                builder.add( object.getName() );
                builder.add( static_cast<uint8>( object.isActiveSelf() ? 1 : 0 ) );
                object.forEachComponent( [&builder]( const Component* pComponent )
                {
                    if ( pComponent->isTransient() == false ) // 붙인 쪽이 다시 붙이는 파생 컴포넌트는 상태가 아니다
                        pComponent->hashCombineState( builder );
                } );
                return builder.finish();
            }

            /** @brief 요약(`appendDigest`)에 싣는 이름 해시입니다. `compute` 가 접는 이름과 같게 대소문자를 무시한다. */
            static uint32 hashDigestName( const string& name )
            {
                Hasher builder;
                builder.add( name, TextCase::IgnoreCase );
                return static_cast<uint32>( builder.finish() );
            }
        };
    } // namespace

    uint64 GameObjectHash::compute( const SceneIterationKey& key, const GameObjectManager& manager )
    {
        // 오브젝트 해시를 (이름, 해시) 정수 순으로 접는다 — 실수 비교로 정렬하면 NaN 에서 순서가 깨진다(std::sort 미정의 동작).
        vector<GameObjectHash> listObject;
        collectObjects( key, manager, listObject );
        return fold( listObject );
    }

    uint64 GameObjectHash::fold( const vector<GameObjectHash>& listObject )
    {
        Hasher builder;
        for ( const GameObjectHash& object : listObject )
        {
            builder.add( object._name, TextCase::IgnoreCase ); // `addName` 과 같은 값 — 오브젝트 이름은 글로 들었다
            builder.add( object._hash );
        }
        return builder.finish();
    }

    void GameObjectHash::collectObjects( const SceneIterationKey& key, const GameObjectManager& manager, vector<GameObjectHash>& outListObject )
    {
        // 비용은 이름 있는 오브젝트 × 컴포넌트 수의 가상 호출이다 — 이력이 켜진 틱에만 돈다. 측정은 이 구간과 오브젝트 수 카운터로 본다.
        SW_PROFILE_SCOPE( "GT.StateHash.collect" );
        // 리플레이 기록은 틱마다 같은 목록으로 부른다. 비우고 새로 넣으면 짧은 문자열 칸을 넘는 이름마다 틱마다 힙에 다시 잡으므로, 있는 칸의 문자열 버퍼에 덮어쓴다.
        size_t objectCount = 0;
        manager.forEachGameObject( key, [&outListObject, &objectCount]( const GameObject* pObject )
        {
            if ( pObject->getName().empty() || pObject->isTransient() ) // 세운 쪽이 상태에서 다시 세우는 파생 오브젝트는 상태가 아니다
                return;
            GameObjectHash& object = objectCount < outListObject.size() ? outListObject[objectCount] : outListObject.emplace_back();
            ++objectCount;
            object._name = pObject->getName().c_str();
            object._hash = GameObjectHashInternal::hashObject( *pObject );
        } );
        outListObject.resize( objectCount );
        SW_PROFILE_COUNT( "GT.StateHash.objects", static_cast<uint32>( outListObject.size() ) );
        VectorUtil::sort( outListObject, []( const GameObjectHash& left, const GameObjectHash& right )
        {
            return left._name != right._name ? left._name < right._name : left._hash < right._hash;
        } );
    }

    bool GameObjectHash::tryGetDifferingObjects( const vector<GameObjectHash>& listLeft, const vector<GameObjectHash>& listRight, vector<string>& outListName )
    {
        outListName.clear();
        const auto less = []( const GameObjectHash& first, const GameObjectHash& second )
        {
            return first._name != second._name ? first._name < second._name : first._hash < second._hash;
        };
        vector<GameObjectHash> listSortedLeft  = listLeft;
        vector<GameObjectHash> listSortedRight = listRight;
        VectorUtil::sort( listSortedLeft, less );
        VectorUtil::sort( listSortedRight, less );
        size_t leftIndex  = 0;
        size_t rightIndex = 0;
        while ( leftIndex < listSortedLeft.size() || rightIndex < listSortedRight.size() )
        {
            const bool bLeftOnly  = rightIndex >= listSortedRight.size() || ( leftIndex < listSortedLeft.size() && less( listSortedLeft[leftIndex], listSortedRight[rightIndex] ) );
            const bool bRightOnly = leftIndex >= listSortedLeft.size() || ( rightIndex < listSortedRight.size() && less( listSortedRight[rightIndex], listSortedLeft[leftIndex] ) );
            if ( bLeftOnly )
            {
                outListName.push_back( listSortedLeft[leftIndex++]._name );
            }
            else if ( bRightOnly )
            {
                outListName.push_back( listSortedRight[rightIndex++]._name );
            }
            else
            {
                ++leftIndex;
                ++rightIndex;
            }
        }
        VectorUtil::sortUnique( outListName ); // 병합 순서라 이미 오름차순이다
        return outListName.empty() == false;
    }

    void GameObjectHash::appendDigest( const vector<GameObjectHash>& listObject, vector<uint8>& outBytes )
    {
        for ( const GameObjectHash& object : listObject )
        {
            ByteOrderCodec::appendUint32( outBytes, GameObjectHashInternal::hashDigestName( object._name ) );
            ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( object._hash ) );
        }
    }

    bool GameObjectHash::tryGetDifferingFromDigest( const vector<uint8>& digest, const vector<GameObjectHash>& listObject, vector<string>& outListName )
    {
        outListName.clear();
        if ( digest.size() % kDigestEntryBytes != 0 )
            return false;
        // 두 쪽을 (이름, 해시 아래 32 비트) 목록으로 맞춘 뒤 `tryGetDifferingObjects` 로 견준다. 기록 쪽 이름은 재생 쪽에서 이름 해시가 같은 오브젝트의 이름이다.
        vector<GameObjectHash>        listReplayed;
        unordered_map<uint32, size_t> mapNameHashToIndex; // 이름 해시가 겹치면 먼저 나온 것을 쓴다(`emplace` 가 뒤의 것을 버린다)
        listReplayed.reserve( listObject.size() );
        mapNameHashToIndex.reserve( listObject.size() );
        for ( const GameObjectHash& object : listObject )
        {
            GameObjectHash& replayed = listReplayed.emplace_back();
            replayed._name           = object._name;
            replayed._hash           = static_cast<uint32>( object._hash );
            mapNameHashToIndex.emplace( GameObjectHashInternal::hashDigestName( object._name ), listReplayed.size() - 1 );
        }
        vector<GameObjectHash> listRecorded;
        listRecorded.reserve( digest.size() / kDigestEntryBytes );
        ByteReader reader( digest.data(), digest.size() );
        while ( reader.getRemainingByteCount() > 0 )
        {
            const uint32    nameHash = reader.readUint32();
            GameObjectHash& recorded = listRecorded.emplace_back();
            recorded._hash           = reader.readUint32();
            const auto found         = mapNameHashToIndex.find( nameHash );
            if ( found != mapNameHashToIndex.end() )
            {
                recorded._name = listReplayed[found->second]._name;
            }
            else
            {
                recorded._name = "#";
                HexUtil::appendUint64( recorded._name, nameHash, 8 );
            }
        }
        // 반환 값은 요약을 읽었는지다. 다른 것이 있는지는 부르는 쪽이 @p outListName 으로 본다.
        (void)tryGetDifferingObjects( listRecorded, listReplayed, outListName );
        return true;
    }
} // namespace sw
