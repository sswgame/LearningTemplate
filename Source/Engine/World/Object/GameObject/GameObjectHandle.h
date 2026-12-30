/**
 * @file GameObjectHandle.h
 * @brief 게임 오브젝트 핸들입니다. 프레임을 넘겨 들고 있을 때는 핸들을, 지금 바로 쓸 때만 `GameObject*` 를 씁니다.
 *
 * @note 정수 하나(objectID 와 핸들 세대)뿐인 값 형식(`REFLECT( Value )`)이라 오브젝트 헤더를 include 하지 않습니다(`ComponentHandle` 과 같다).
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Hasher;
    struct StateHashContextBase;

    /**
     * @brief GameObject 를 objectID 와 핸들 세대로 가리키는 값 타입 핸들입니다.
     * @details 오브젝트·컴포넌트를 가리키는 방법은 둘뿐입니다.
     *          - `GameObject*` / `Component*` — 빌리기. 지금 부른 함수 안에서, 길어야 이번 프레임 안에서만 씁니다.
     *          - `GameObjectHandle` / `ComponentHandle` — 보관. 프레임을 넘겨 들고 있을 때 씁니다. 쓸 때마다
     *            `GameObjectManager::resolveGameObject` / `resolveComponent` 로 풀고, 대상이 파괴됐으면 nullptr 을 받습니다.
     *
     *          objectID 는 매니저가 단조 증가로 발급하고 다시 쓰지 않으므로, 파괴된 대상의 핸들이 다른 오브젝트로
     *          풀리는 일이 없습니다. 이름을 바꿔도 끊기지 않습니다. 에디터 되돌리기 · 플레이 세션 복원 · 핫 리로드는
     *          오브젝트를 다시 만들 때 같은 objectID 와 componentID 를 복원하므로, 그 너머로도 핸들이 이어집니다.
     *
     *          풀이 돌려받은 오브젝트는 파괴되지 않아 objectID 가 같습니다. 그래서 풀은 돌려받을 때 오브젝트의 핸들 세대를 올립니다
     *          (`GameObject::invalidateHandles`) — 앞 생을 가리키던 핸들은 파괴된 대상처럼 nullptr 로 풀리고, 다시 꺼낸 생을 보지 못합니다
     *          (유니티 DOTS `Entity` 의 Index · Version, 언리얼 `FWeakObjectPtr` 의 일련번호 자리).
     *
     *          objectID 는 매니저마다 따로 셉니다. 그래서 핸들은 자기를 만든 매니저 안에서만 뜻이 있습니다.
     *
     * @note 이름으로 찾는 참조를 두지 말 것 — 이름을 바꾸면 끊기고, 옛 이름으로 새 오브젝트가 생기면 조용히 그쪽을 가리키며,
     *       타입으로 찾으면 같은 타입 컴포넌트가 둘일 때 첫 번째를 잡습니다.
     */
    REFLECT( Value )
    class GameObjectHandle
    {
    public:
        REFLECT_BODY();

        /** @brief 무효 핸들을 만듭니다. */
        constexpr GameObjectHandle() noexcept = default;

        /** @brief objectID 를 담는 비트 수입니다. 나머지 위 16 비트가 핸들 세대입니다. */
        static constexpr uint32 kObjectIDBits = 48;
        /** @brief 담을 수 있는 가장 큰 objectID 입니다. */
        static constexpr uint64 kMaxObjectID = ( uint64{ 1 } << kObjectIDBits ) - 1;
        /**
         * @brief 가장 큰 핸들 세대입니다. 여기서 한 번 더 올리면 0 으로 감겨 첫 생의 핸들이 새 생으로 풀리므로, 이 세대에 닿은 오브젝트는 풀에 돌려 쓰지 않고 지운다(`GameObject::invalidateHandles`).
         * @details 유니티 DOTS `Entity.Version` · 언리얼 `FWeakObjectPtr` 일련번호는 32 비트지만 여기서는 objectID 48 비트와 한 정수에 싣는다(핸들 값이 아카이브 · 텍스트 키라 넓히면 와이어가 바뀐다).
         */
        static constexpr uint16 kMaxGeneration = 0xFFFF;

        /** @brief 오브젝트의 id 와 지금 핸들 세대로 핸들을 만듭니다. 오브젝트가 있으면 `GameObject::getHandle` 을 부르십시오 — id 만 알면 그 생을 모릅니다. */
        static constexpr GameObjectHandle make( uint64 objectID, uint16 generation ) noexcept { return fromValue( objectID | ( static_cast<uint64>( generation ) << kObjectIDBits ) ); }
        /** @brief 담긴 값 그대로의 핸들입니다 — `value()` 를 되돌릴 때와, 로드가 풀기 전에 파일의 저장 id(64비트)를 잠시 담을 때만 씁니다. 0 은 무효입니다. */
        static constexpr GameObjectHandle fromValue( uint64 value ) noexcept
        {
            GameObjectHandle handle;
            handle._value = value;
            return handle;
        }

        /** @brief 담긴 값 그대로입니다. 핸들을 모르는 자료(번호만 든 모델 · 아카이브 · 텍스트)에 같은 생을 가리키는 키로 싣습니다. */
        [[nodiscard]] constexpr uint64 value() const noexcept { return _value; }
        /** @brief 해시 컨테이너 키 값(`DefaultHash`)입니다. 버킷 섞기는 표가 하므로 값 그대로 둔다 — 구현마다 다른 `std::hash<uint64>` 에 기대지 않는다. */
        [[nodiscard]] constexpr uint64 computeHash() const noexcept { return _value; }
        /** @brief 가리키는 오브젝트의 ID 를 반환합니다. */
        [[nodiscard]] constexpr uint64 objectID() const noexcept { return _value & kMaxObjectID; }
        /** @brief 만들 때의 핸들 세대입니다. 오브젝트의 지금 세대와 다르면 앞 생을 가리킵니다. */
        [[nodiscard]] constexpr uint16 generation() const noexcept { return static_cast<uint16>( _value >> kObjectIDBits ); }
        /** @brief 무효 핸들이 아니면 true 입니다. 대상이 아직 살아 있는지는 매니저로 조회해 봐야 압니다. */
        [[nodiscard]] constexpr bool     isValid() const noexcept { return _value != 0; }
        [[nodiscard]] constexpr explicit operator bool() const noexcept { return isValid(); }

        friend constexpr bool operator==( GameObjectHandle lhs, GameObjectHandle rhs ) noexcept { return lhs._value == rhs._value; }
        friend constexpr bool operator!=( GameObjectHandle lhs, GameObjectHandle rhs ) noexcept { return ( lhs == rhs ) == false; }
        /** @brief objectID 순입니다(같은 오브젝트의 생은 세대 순) — 결정론 순서가 풀 재사용 횟수를 따르지 않는다. */
        friend constexpr bool operator<( GameObjectHandle lhs, GameObjectHandle rhs ) noexcept
        {
            return lhs.objectID() != rhs.objectID() ? lhs.objectID() < rhs.objectID() : lhs._value < rhs._value;
        }

        /** @brief 저장 글(`value()` 의 10 진 글)입니다. 오브젝트 상태 문맥은 이 글 대신 저장 id 로 적는다(`ObjectStateSerializer`). */
        [[nodiscard]] SW_API string toText() const;
        /** @brief 저장 글을 읽습니다. 읽지 못하면 false 이고 값은 그대로입니다. */
        [[nodiscard]] SW_API bool assign( string_view text );
        /** @brief 사람이 읽는 글(objectID)입니다. */
        [[nodiscard]] SW_API string toString() const;
        /**
         * @brief 가리키는 오브젝트의 이름으로 접습니다. 비었으면 0, 매니저에서 찾지 못하면(지워진 대상) 2 를 접습니다. @p context 는 `StateHashContext` 입니다.
         * @details objectID 는 엔진 범위 발급기가 단조로 낸다. 키 복원은 같은 프로세스에서 오브젝트 id 를 지키지만 그 뒤에 세운 오브젝트(버린 픽업)는 기록 때와 다른 id 를 받아,
         *          그것을 가리키는 칸(상호작용 대상)이 재생에서만 갈렸다. 씬 상태 해시가 오브젝트를 이름으로 짝짓는 것(`GameObjectHash::collectObjects`)과 같은 정체를 쓴다.
         */
        SW_API void hashState( Hasher& inoutHasher, const StateHashContextBase& context ) const;

    private:
        uint64 _value{ 0 };
    };
} // namespace sw
