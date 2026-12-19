/**
 * @file IntrusiveList.h
 * @brief 마디가 제 링크를 품는 침입형 이중 연결 목록입니다(언리얼 `TIntrusiveDoubleLinkedList` 자리). 할당하지 않고 상수 초기화되어 정적 초기화 · 스핀 잠금 안에서 쓴다.
 * @details 잠금은 목록 주인이 잡는다. 링크는 주인 객체 주소를 들어(`getOwner`) 순회가 주인을 바로 얻는다 — 주인이 링크 형식을 바탕으로 물려받지 않으므로
 *          내보내는 클래스(`SW_API`)에 내보내지 않는 바탕 경고(C4275)가 없고, 링크 칸이 private 이어도 주인의 멤버 함수가 목록 연산을 부른다.
 */
#pragma once

namespace sw
{
    template <typename T>
    class IntrusiveList;

    /**
     * @class IntrusiveListLink
     * @brief 목록 마디 하나의 이웃 칸입니다. 주인 객체의 멤버로 두고 `this` 로 짓는다. 복사하지 않는다 — 자리를 옮길 때는 `IntrusiveList::replace`.
     */
    template <typename T>
    class IntrusiveListLink
    {
    public:
        explicit constexpr IntrusiveListLink( T* pOwner ) noexcept
            : _pOwner{ pOwner }
        {
        }
        IntrusiveListLink( const IntrusiveListLink& )            = delete;
        IntrusiveListLink& operator=( const IntrusiveListLink& ) = delete;

        [[nodiscard]] T*                       getOwner() const noexcept { return _pOwner; }
        [[nodiscard]] const IntrusiveListLink* getNext() const noexcept { return _pNext; }

    private:
        friend class IntrusiveList<T>;

        T*                 _pOwner;
        IntrusiveListLink* _pPrevious{ nullptr };
        IntrusiveListLink* _pNext{ nullptr };
    };

    /**
     * @class IntrusiveList
     * @brief 침입형 이중 연결 목록의 머리입니다. 넣기는 앞에, 빼기 · 자리 옮기기는 O(1) 입니다.
     */
    template <typename T>
    class IntrusiveList
    {
    public:
        using Link = IntrusiveListLink<T>;

        constexpr IntrusiveList() noexcept               = default;
        IntrusiveList( const IntrusiveList& )            = delete;
        IntrusiveList& operator=( const IntrusiveList& ) = delete;

        [[nodiscard]] const Link* getHead() const noexcept { return _pHead; }

        /** @brief @p link 가 이 목록에 올라 있으면 true 입니다. 빠진 링크는 이웃이 비어 있다(`remove` · `clear`). */
        [[nodiscard]] bool contains( const Link& link ) const noexcept { return link._pPrevious != nullptr || _pHead == &link; }

        /** @brief @p link 를 맨 앞에 넣습니다. 올라 있지 않은 링크여야 합니다. */
        void pushFront( Link& link ) noexcept
        {
            link._pPrevious = nullptr;
            link._pNext     = _pHead;
            if ( _pHead != nullptr )
                _pHead->_pPrevious = &link;
            _pHead = &link;
        }

        /** @brief @p link 를 뺍니다. 올라 있는 링크여야 합니다. */
        void remove( Link& link ) noexcept
        {
            if ( link._pPrevious != nullptr )
                link._pPrevious->_pNext = link._pNext;
            else
                _pHead = link._pNext;
            if ( link._pNext != nullptr )
                link._pNext->_pPrevious = link._pPrevious;
            link._pPrevious = nullptr;
            link._pNext     = nullptr;
        }

        /** @brief 올라 있는 @p from 의 자리에 @p to 를 놓습니다(주인이 옮겨 갈 때). @p to 는 올라 있지 않아야 하고 @p from 은 빠진 상태가 됩니다. */
        void replace( Link& from, Link& to ) noexcept
        {
            to._pPrevious = from._pPrevious;
            to._pNext     = from._pNext;
            if ( to._pPrevious != nullptr )
                to._pPrevious->_pNext = &to;
            else
                _pHead = &to;
            if ( to._pNext != nullptr )
                to._pNext->_pPrevious = &to;
            from._pPrevious = nullptr;
            from._pNext     = nullptr;
        }

        /** @brief 모든 링크를 뺍니다(주인은 건드리지 않는다). */
        void clear() noexcept
        {
            Link* pLink = _pHead;
            while ( pLink != nullptr )
            {
                Link* const pNext = pLink->_pNext;
                pLink->_pPrevious = nullptr;
                pLink->_pNext     = nullptr;
                pLink             = pNext;
            }
            _pHead = nullptr;
        }

        /** @brief 앞부터 주인마다 @p fn( T& ) 를 부릅니다. 도는 동안 목록을 고치지 않는다. */
        template <typename Fn>
        void forEach( Fn&& fn ) const
        {
            for ( const Link* pLink = _pHead; pLink != nullptr; pLink = pLink->_pNext )
            {
                fn( *pLink->_pOwner );
            }
        }

        /** @brief 앞부터 @p predicate( T& ) 가 true 인 첫 주인입니다. 없으면 nullptr 입니다. */
        template <typename Predicate>
        [[nodiscard]] T* findIf( Predicate&& predicate ) const
        {
            for ( const Link* pLink = _pHead; pLink != nullptr; pLink = pLink->_pNext )
            {
                if ( predicate( *pLink->_pOwner ) )
                    return pLink->_pOwner;
            }
            return nullptr;
        }

    private:
        Link* _pHead{ nullptr };
    };
} // namespace sw
