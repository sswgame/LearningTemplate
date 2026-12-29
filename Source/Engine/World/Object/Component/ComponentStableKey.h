/**
 * @file ComponentStableKey.h
 * @brief 오브젝트 안에서 컴포넌트를 가리키는 안정 키입니다. 형식은 고정 지역 id 의 `#<16자리 16진>` 입니다(감사 A-2).
 * @details 포인터도 런타임 id 도 씬을 다시 열면 바뀝니다. 씬 파일의 부착 대상(`SceneComponent::_attachComponent`), 프리팹 덮어쓰기(`PrefabOverrides`),
 *          세이브의 컴포넌트 핸들 · 정체(`ObjectStateSerializer`), 에디터 선택 복원이 이 키로 컴포넌트를 되찾습니다. 규칙은 여기 하나입니다.
 *          예전 키 `이름#n`(같은 이름 가운데 몇 번째)은 순번이라 앞 형제를 지우거나 끼우면 덮어쓰기 · 쌓인 세이브가 경고 없이 다른 대상으로 갔다 —
 *          유니티 fileID, 언리얼 SCS 노드의 변수 GUID, Godot 의 고유 노드 이름처럼 저작 때 정한 id 로 바꿨다.
 *          옛 키(`이름#n`) 글은 받지 않는다 — 저장소의 씬 · 프리팹은 모두 id 키로 옮겼다(`findComponent` · `matchesKey` 는 지역 id 키만 푼다).
 *          id 를 적지 않은 컴포넌트(이름으로 막 만든 것)는 이름과 순번에서 결정적으로 정하고(`resolveLocalIDs`), 구조를 바꾸기 전(지우기 · 순서 바꾸기 ·
 *          이름 바꾸기)에 굳힌다(`freezeLocalIDs`). 코드가 붙인 것(`GameObject::addComponent`)은 같은 값을 붙일 때 적는다(`freezeLocalID`). 난수 id 는 에디터 복사만 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class Component;
    class GameObject;

    /**
     * @class ComponentStableKey
     * @brief 컴포넌트 안정 키(`#<16진>`)를 만들고 해석합니다. 파일 머리말 참고.
     */
    class SW_API ComponentStableKey
    {
    public:
        /** @brief 한 오브젝트의 컴포넌트 하나 — 이름(없으면 타입)과 적힌 지역 id(0 이면 없음). `resolveLocalIDs` 가 `_resolved` 를 채운다. */
        struct LocalIDSlot
        {
            string _baseName;
            uint64 _storedID{ 0 };
            uint64 _resolved{ 0 };
        };

        /** @brief 지역 id 키의 머리 글자입니다. */
        static constexpr utf8 kLocalIDPrefix = '#';

        /**
         * @brief 한 오브젝트의 컴포넌트 목록(@p inoutListSlot, 오브젝트 순서)의 지역 id 를 정합니다. 적힌 id 는 그대로, 없는 것은 `이름#순번` 글의 64 비트 해시입니다.
         * @details 해시가 적힌 id 와 겹치거나 0 이면 같은 글로 다시 섞는다(결정적 — 같은 목록은 늘 같은 답). 같은 목록을 C++ 오브젝트(`getLocalID`)와
         *          XML 글(`PrefabOverrides`)이 같은 규칙으로 푼다. 적힌 id 끼리 겹친 것은 여기서 고치지 않는다 — 상태 로드가 거절한다(`findDuplicateLocalID`).
         */
        static void resolveLocalIDs( vector<LocalIDSlot>& inoutListSlot );
        /**
         * @brief 앞 형제와 같은 지역 id 가 적힌 @p owner 의 첫 컴포넌트입니다. 없으면 nullptr 입니다. 상태를 읽은 직후 로더가 부른다(`ObjectStateSerializer`).
         * @details 같은 id 가 둘이면 `findComponent` 가 앞의 것만 돌려줘 부착 · 덮어쓰기 · 핸들이 뒤의 것을 가리킬 길이 없다. 손 · 병합으로 겹친 파일이라
         *          어느 쪽이 참조의 대상인지 알 수 없으므로 새 id 를 주어 고치지 않고 로드 오류로 멈춘다.
         */
        static const Component* findDuplicateLocalID( const GameObject& owner );

        /** @brief 컴포넌트의 지역 id 입니다(적힌 것, 없으면 `resolveLocalIDs` 의 값). nullptr 이면 0 입니다. */
        static uint64 getLocalID( const Component* pComp );
        /**
         * @brief 오브젝트의 id 없는 컴포넌트마다 지금 정해진 id 를 적어 굳힙니다. 형제 구조를 바꾸기 전에 부른다 — 굳히지 않으면 순번이 바뀌어 id 가 따라 바뀐다.
         * @details `GameObject::removeComponent` · `moveComponent` 와 에디터 이름 바꾸기가 부른다. 로드 중에는 부르지 않는다(뒤 형제의 적힌 id 를 아직 읽지 않았다).
         */
        static void freezeLocalIDs( GameObject& owner );
        /**
         * @brief 코드가 막 붙인 @p pComp 하나에 지금 정해진 id(`getLocalID`)를 적습니다. 이미 적혀 있으면 그대로입니다. 형제는 굳히지 않는다.
         * @details `GameObject::addComponent` 가 부른다. 끝에 붙은 컴포넌트라 앞 형제의 순번 · id 는 바뀌지 않는다.
         */
        static void freezeLocalID( Component* pComp );
        /** @brief 에디터가 복사한 컴포넌트(@p pComp)에 오브젝트 안에서 겹치지 않는 난수 id 를 줍니다. 같은 오브젝트에 상태를 베껴 붙이면 원본의 id 가 따라온다. */
        static void assignFreshLocalID( Component* pComp );
        /** @brief 운영체제 난수 64 비트 지역 id(0 이 아님)입니다 — 겹침 검사는 부르는 쪽이 한다(중첩 프리팹 노드의 id 도 이것으로 만든다). */
        static uint64 makeRandomLocalID();
        /** @brief 값을 베껴 덮어쓴 컴포넌트(@p pComp — 에디터 값 붙여 넣기)의 지역 id 를 덮기 전 값 @p localID 로 되돌립니다. 베낀 글에 원본의 id 가 들어 있다. */
        static void restoreLocalID( Component* pComp, uint64 localID );

        /** @brief 컴포넌트의 키(`#<16진>`)입니다. nullptr 이면 빈 문자열입니다. */
        static string makeKey( const Component* pComp );
        /** @brief 지역 id @p localID 의 키입니다. */
        static string formatKey( uint64 localID );
        /** @brief 키 @p key 의 지역 id 입니다. 지역 id 키가 아니면(옛 키 `이름#n` · 틀린 글) 없음입니다. */
        static optional<uint64> parseKey( string_view key );

        /** @brief 지역 id 키가 가리키는 컴포넌트입니다. 지역 id 키가 아니거나(옛 키 `이름#n` 포함) 없으면 nullptr 입니다. */
        static Component* findComponent( GameObject* pOwner, string_view key );
        /** @brief 읽기만 하는 쪽(프리팹 원형과 견주기)의 판입니다. 찾기는 소유자를 바꾸지 않는다. */
        static const Component* findComponent( const GameObject* pOwner, string_view key ) { return findComponent( const_cast<GameObject*>( pOwner ), key ); }

        /** @brief 키의 이름 부분입니다. 컴포넌트 이름, 비어 있으면 타입 이름(짧은 것 → 정규화된 것 → "Component")입니다. */
        static string_view getBaseName( const Component* pComp );
    };
} // namespace sw
