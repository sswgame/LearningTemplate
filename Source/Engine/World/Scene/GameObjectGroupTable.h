/**
 * @file GameObjectGroupTable.h
 * @brief 씬 서브시스템이 지은 오브젝트 id → 그 오브젝트를 든 묶음(셀 조각 · 레이어 묶음 · 하위 레벨)의 표입니다.
 * @details 스트리밍 · 데이터 레이어 · 하위 레벨이 같은 표 · 놓기 · 조상 걷기를 쓴다. 묶음에 든 씬 오브젝트에 붙은 자식(중첩 프리팹 부품)은 묶음이 다시 지을 때 함께 서므로
 *          조상이 들었으면 그 묶음 몫이다. 부모가 지워져도 남는 것(탑승자, `GameObject::isKeptWhenParentDestroyed`)에서 걷기를 멈춘다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"

namespace sw
{
    /**
     * @class GameObjectGroupTable
     * @brief 오브젝트 id → 묶음 값(@p TOwner)입니다.
     */
    template <typename TOwner>
    class GameObjectGroupTable
    {
    public:
        void clear() { _ownerMap.clear(); }
        bool empty() const { return _ownerMap.empty(); }
        bool contains( uint64 objectID ) const { return ContainerUtil::contains( _ownerMap, objectID ); }
        void set( uint64 objectID, const TOwner& owner ) { _ownerMap[objectID] = owner; }
        void erase( uint64 objectID ) { _ownerMap.erase( objectID ); }

        /** @brief 오브젝트 @p objectID 를 든 묶음입니다. 없으면 nullptr 입니다. */
        const TOwner* find( uint64 objectID ) const
        {
            const auto ownerIt = _ownerMap.find( objectID );
            return ownerIt != _ownerMap.end() ? &ownerIt->second : nullptr;
        }

        /** @brief 오브젝트 @p objectID 를 표에서 빼고 든 묶음을 돌려줍니다(지운 오브젝트를 묶음 목록에서 빼는 쪽이 쓴다). 없으면 nullopt 입니다. */
        optional<TOwner> take( uint64 objectID )
        {
            const auto ownerIt = _ownerMap.find( objectID );
            if ( ownerIt == _ownerMap.end() )
                return nullopt;
            const TOwner owner = ownerIt->second;
            _ownerMap.erase( ownerIt );
            return owner;
        }

        /** @brief @p pObject 나 함께 지워지는 조상이 든 묶음입니다(파일 머리말의 걷기 규칙). 없으면 nullptr 입니다. */
        template <typename TObject>
        const TOwner* findInChain( const TObject* pObject ) const
        {
            if ( _ownerMap.empty() )
                return nullptr;
            for ( ; pObject != nullptr; pObject = pObject->isKeptWhenParentDestroyed() ? nullptr : pObject->getParent() )
            {
                const TOwner* const pOwner = find( pObject->getObjectID() );
                if ( pOwner != nullptr )
                    return pOwner;
            }
            return nullptr;
        }

    private:
        unordered_map<uint64, TOwner> _ownerMap;
    };
} // namespace sw
