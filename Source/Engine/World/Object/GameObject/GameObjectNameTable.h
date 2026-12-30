/**
 * @file GameObjectNameTable.h
 * @brief 씬 하나의 오브젝트 이름 표입니다. 이름을 유일하게 만들고(번호 재사용), 이름과 밑 이름으로 오브젝트를 찾습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class GameObject;

    /**
     * @class GameObjectNameTable
     * @brief 이름 → 오브젝트, 밑 이름 → 오브젝트들, 밑 이름마다의 번호 상태를 함께 맞춥니다. `GameObjectManager` 가 하나 가진다.
     * @details 잠금을 모른다. 매니저가 `SW_GUARDED_BY` 로 들고 있어 고치는 메서드는 배타 잠금, const 메서드는 공유 잠금 아래에서만 부른다(`ComponentPoolTable` 과 같다).
     *          오브젝트의 이름 칸은 고치지 않는다. 정해진 이름을 돌려주고 매니저가 적는다.
     *
     *          지연 파괴 대기 오브젝트는 표에 남아 있지만 이름으로 찾을 수 없고, 그 이름은 비어 있는 것으로 본다. 모듈 리로드나 RHI 교체 때 새 인스턴스가 옛 오브젝트가
     *          아직 사라지기 전에 같은 이름을 만들기 때문이다. 대신 빼는 쪽은 항목이 자기 것일 때만 지운다.
     */
    class GameObjectNameTable
    {
    public:
        /** @brief 번호를 붙일 밑 이름의 최대 바이트 수입니다. `_` 와 번호(10 자리)를 더해도 이름 버퍼(128)에 든다. 글자 경계에서 자른다. */
        static constexpr size_t kMaxBaseNameBytes = 96;

        GameObjectNameTable()                                        = default;
        GameObjectNameTable( const GameObjectNameTable& )            = delete;
        GameObjectNameTable& operator=( const GameObjectNameTable& ) = delete;

        /** @brief @p name 의 밑 이름입니다. 끝이 `_` + 0 으로 시작하지 않는 숫자면 그것을 뗀다(`Tree_3` → `Tree`, `Tree_03` · `Tree_` 는 그대로). */
        static string_view computeBaseName( string_view name );

        /** @brief @p pObject 를 @p requested 이름으로 올리고 받은 이름을 돌려줍니다. 살아 있는 오브젝트가 쓰는 이름이면 번호를 붙인다. */
        [[nodiscard]] hashed_string add( const hashed_string& requested, GameObject* pObject );
        /** @brief @p pObject 의 이름을 @p oldName 에서 @p newName 으로 옮기고 받은 이름을 돌려줍니다. */
        [[nodiscard]] hashed_string rename( const hashed_string& oldName, const hashed_string& newName, GameObject* pObject );
        /** @brief @p pObject 를 지금 이름에서 뺍니다. 번호를 붙여 만든 이름이면 그 번호를 반납합니다. */
        void remove( GameObject* pObject );
        /** @brief 이름이 @p name 인 살아 있는 오브젝트입니다. 없으면 nullptr 입니다. */
        GameObject* find( const hashed_string& name ) const;
        /**
         * @brief 밑 이름이 @p baseName 인 살아 있는 오브젝트(`Tree` · `Tree_2` · `Tree_7` …)를 @p outListGameObject 에 채웁니다(먼저 비운다, 순서는 약속하지 않는다).
         * @details 비용은 그 밑의 오브젝트 수다 — 씬을 돌지 않는다(틱에서도 부를 수 있는 좁은 질의). @p TObject 는 `GameObject` 와 `const GameObject` 둘이다(.cpp 에서 명시 인스턴스화).
         */
        template <typename TObject>
        void collectByBaseName( const hashed_string& baseName, vector<TObject*>& outListGameObject ) const;
        /** @brief 이름과 번호 상태를 모두 비웁니다. */
        void clear();

    private:
        /**
         * @struct NameEntry
         * @brief 이름 표의 값입니다. 오브젝트와, 번호를 붙여 만든 이름이면 그 밑 이름과 번호를 담습니다.
         */
        struct NameEntry
        {
            GameObject*   _pObject{ nullptr };
            hashed_string _baseName{};  ///< 번호를 붙인 밑 이름이다(`Bullet_7` 이면 `Bullet`). 번호를 붙이지 않았으면 비어 있다
            uint32        _suffix{ 0 }; ///< 붙인 번호다. 0 이면 번호를 붙이지 않은 이름이다
        };

        /**
         * @struct NameSuffixState
         * @brief 밑 이름 하나의 번호 상태입니다. 다음 새 번호와, 지운 오브젝트가 반납한 번호들을 담습니다.
         * @details 번호를 계속 올리기만 하면 안 된다. 번호마다 `hashed_string` 을 새로 intern 하는데 intern 풀은 전역이고(`HashedStringPool::kCapacity`)
         *          한번 들어간 문자열은 나가지 않는다. 같은 이름으로 스폰과 파괴를 거듭하는 게임(총알)은 결국 풀을 채우고, 그 뒤로 엔진의
         *          모든 새 `hashed_string`(에셋 경로, 태그, 프로퍼티 이름)이 None 이 된다. 번호를 재사용하면 번호 수는 같은 이름으로
         *          동시에 살아 있던 오브젝트 수를 넘지 않는다. 재사용도 O(1) 이다(맨 뒤에서 꺼낸다). 그래도 id 표(`ObjectIDTable`)는 풀보다
         *          많은 오브젝트를 받으므로 번호 이름이 새로 넣은 수가 프로세스 몫(`HashedStringPool::tryClaimNumberedName`)에 닿으면 더 intern 하지 않고 멈춘다.
         */
        struct NameSuffixState
        {
            uint32                               _nextSuffix{ 2 }; ///< 빈 번호가 없을 때 쓸 다음 새 번호다. 첫 중복은 `_2` 이다
            IDAllocator<uint32, IDPolicy::Reuse> _freeSuffix{};    ///< 지운 오브젝트가 반납한 번호 목록이다
        };

        /** @brief 고유 이름을 만듭니다. 번호를 붙였으면 그 밑 이름과 번호를 @p outEntry 에 적습니다(`_pObject` 는 건드리지 않습니다). 번호는 밑 이름마다 지운 것부터 재사용한다. */
        hashed_string makeUniqueName( const hashed_string& requested, NameEntry& outEntry );
        /** @brief 지울 항목이 번호를 붙여 만든 이름이면 그 번호를 밑 이름의 빈 번호로 반납합니다. 항목은 부르는 쪽이 지웁니다. */
        void releaseNameSuffix( const NameEntry& nameEntry );
        /** @brief 이름이 살아 있는 오브젝트에 쓰이고 있으면 true 입니다. */
        bool isNameTaken( const hashed_string& name ) const { return find( name ) != nullptr; }
        /** @brief @p pObject 를 이름 @p name 의 밑 이름 색인에서 뺍니다. 없으면 할 일이 없습니다. */
        void removeBaseName( const hashed_string& name, GameObject* pObject );

    private:
        unordered_map<hashed_string, NameEntry>       _mapNameToObject;
        unordered_map<hashed_string, NameSuffixState> _mapNameSuffix; ///< 밑 이름마다 번호 상태다. 중복 이름을 만드는 비용이 O(1) 이다(언리얼의 MakeUniqueObjectName 에 해당)
        /// 밑 이름(`computeBaseName`)마다 그 이름을 가진 오브젝트 → 그 오브젝트의 온 이름(삭제 대기 포함 — 찾기가 거른다). 이름으로 고르는 질의가 씬을 돌지 않게 한다.
        /// 목록이 아니라 표인 까닭: 같은 밑 이름(총알 N 개)을 한 프레임에 지우면 목록 빼기가 N² 였다.
        unordered_map<hashed_string, unordered_map<GameObject*, hashed_string>> _mapBaseNameToObject;
    };

    extern template void GameObjectNameTable::collectByBaseName<GameObject>( const hashed_string&, vector<GameObject*>& ) const;
    extern template void GameObjectNameTable::collectByBaseName<const GameObject>( const hashed_string&, vector<const GameObject*>& ) const;
} // namespace sw
