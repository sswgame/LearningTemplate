/**
 * @file VectorUtil.h
 * @brief 연속 배열(`sw::vector` · `std::vector` · `small_vector`)에 쓰는 도우미입니다. 전부 static 템플릿이고 특정 vector 타입에 묶이지 않습니다.
 *
 * @note 표준 vector 에 없는 연산만 둡니다. 도구 클래스(`StringUtil` · `FileUtil` 처럼)로 부르고, 인자는 `size()` · `back()` · `pop_back()` · `operator[]` 만 씁니다
 *       (`removeIf` · `sortUnique` 는 `begin()` · `end()` · `erase()` 도 씁니다). 읽기만 하는 찾기(`find*` · `contains*` · `allOf` · `sort` · `reverse`)는
 *       `std::size` · `std::begin` 으로 돌므로 C 배열도 받습니다. 포인터 + 개수는 `span<const T>{ pData, count }` 로 감싸 넘깁니다.
 * @note 원소를 도는 찾기는 `std::begin` · `std::size` 를 루프 앞에서 한 번만 받고 원소마다 `size()` · `operator[]` 를 부르지 않습니다. 검사 구성의 `sw::vector` 는
 *       그 접근마다 경합 감지기의 원자 연산을 해서, 워커들이 나눠 읽는 배열(스켈레톤 · 카탈로그)을 원소 단위로 짚으면 캐시 줄 하나를 다툽니다.
 *
 * @details 멤버 기준 찾기(`findBy<&T::_member>`)는 "원소를 돌며 멤버를 비교하고 맞으면 주소를 돌려준다" 는 손 루프를 대신합니다. 키는 데이터
 *          멤버나 인자 없는 const 멤버 함수이고 `std::invoke` 로 읽으므로, 원소가 값 · 원시 포인터 · `unique_ptr` 어느 것이어도 됩니다.
 *          찾은 결과는 키를 가진 객체의 포인터입니다(원소가 값이면 원소의 주소, 포인터 · `unique_ptr` 이면 가리키는 객체).
 *          배열은 lvalue 로만 받습니다. 임시 배열 안을 가리키는 포인터는 컴파일되지 않습니다.
 *          정렬 비교자는 `CompareUtil.h`(`Ascending<&T::_member>`)에 있습니다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/expected.h"

namespace sw
{
    /** @brief 정렬 · 목록 읽기의 방향입니다(SQL `ORDER BY … ASC | DESC`, 유니티 `ListSortDirection` 자리). */
    enum class SortOrder : uint8
    {
        Ascending = 0,
        Descending, ///< 큰 것부터("마지막 N 개" · 표의 큰 값 위)
    };

    /** @brief 정렬이 같은 원소의 원래 순서를 지킬지입니다(`VectorUtil::sort` · `sortRange` 의 템플릿 인자). */
    enum class SortStability : uint8
    {
        Unstable, ///< 순서를 정하지 않는다(`std::sort`)
        Stable,   ///< 원래 순서를 지킨다(`std::stable_sort`). 결정적 순서가 필요한 곳
    };

    /**
     * @struct VectorUtil
     * @brief 연속 배열의 순서 없는 삭제 · 멤버 기준 찾기 같은, 표준 vector 에 없는 연산을 모은 도우미입니다.
     */
    struct SW_API VectorUtil
    {
        /** @brief `VectorUtil::findMaxIndex` 의 결과입니다. 동점을 어떻게 처리할지는 부르는 쪽 규칙이라 값으로만 알린다. */
        struct MaxIndexResult
        {
            int32 _index{ constant::InvalidIndex::kInt32 }; ///< 가장 큰 점수를 낸 첫 번호. 후보가 없으면 -1
            bool  _bTied{ false };                          ///< 같은 최고 점수를 낸 번호가 둘 이상이다

            /** @brief 최고 점수가 하나뿐일 때만 그 번호이고, 후보가 없거나 동점이면 -1 입니다. */
            [[nodiscard]] int32 findUniqueIndex() const { return _bTied ? constant::InvalidIndex::kInt32 : _index; }
        };

        // `findBy` 의 뒤따르는 반환 타입이 이것을 쓰므로 공개 함수보다 먼저 선언한다. 반환 타입에서는 뒤에 선언한 멤버가 보이지 않는다.
    private:
        /** @brief 멤버 포인터 `M C::*` 의 클래스 `C` 입니다(데이터 멤버 · 멤버 함수 둘 다). */
        template <typename TMember>
        struct MemberOwner;
        template <typename TMember, typename TOwner>
        struct MemberOwner<TMember TOwner::*>
        {
            using Type = TOwner;
        };

        /**
         * @brief 원소에서 키 `Member` 를 가진 객체의 주소입니다. 원소가 그 객체(또는 파생)면 원소의 주소, 아니면 원소가 가리키는 객체입니다.
         *        키가 멤버가 아니라 원소를 받는 함수(`&computeHash`)면 원소의 주소입니다.
         */
        template <auto Member, typename TElement>
        static auto* addressOfKeyOwner( TElement& element )
        {
            // `MemberOwner` 는 멤버 포인터에만 있어 안쪽 `if constexpr` 에서만 부른다.
            if constexpr ( std::is_member_pointer_v<decltype( Member )> )
            {
                if constexpr ( std::is_base_of_v<typename MemberOwner<decltype( Member )>::Type, std::remove_cv_t<TElement>> )
                    return std::addressof( element );
                else
                    return &*element;
            }
            else
            {
                return std::addressof( element );
            }
        }

        /**
         * @brief `project` 가 앞의 원소와 같은 값을 내는 첫 원소입니다(제곱 시간). `findDuplicate` · `findDuplicateBy` 의 공용 루프.
         * @details shortcut: 키에 `operator<` · hash 를 요구하지 않으려 제곱 시간이다. 호출처(`findDuplicate` · `findDuplicateBy` · `hasLaterDuplicateBy`)는 모두 로드 ·
         *          `validateRead` · 상태 읽기 · 설정 setter · 에디터 원문이 바뀔 때뿐이고 N 은 저장한 정의 · 상태 목록 길이(수십 ~ 수백, 가장 큰 쪽이 카탈로그 한 그룹의 행 수)다.
         *          틱 · 프레임 경로에서 부르거나 N 이 수천을 넘으면 `unordered_set` 이나 `sortUnique` 로 올린다.
         */
        template <typename TVector, typename TProject>
        [[nodiscard]] static const typename TVector::value_type* findDuplicateProjected( const TVector& list, TProject project )
        {
            const auto   first = std::begin( list );
            const size_t count = std::size( list );
            for ( size_t index = 1; index < count; ++index )
            {
                for ( size_t previous = 0; previous < index; ++previous )
                {
                    if ( project( first[static_cast<ptrdiff_t>( previous )] ) == project( first[static_cast<ptrdiff_t>( index )] ) )
                        return std::addressof( first[static_cast<ptrdiff_t>( index )] );
                }
            }
            return nullptr;
        }

    public:
        /**
         * @brief 크기를 @p count 로 바꾸되 늘어난 원소를 초기화하지 않습니다. 부르는 쪽이 곧 전부 덮어쓰는 버퍼(파일 읽기 · 복사 대상)에만 씁니다.
         * @details `resize` 는 늘어난 구간을 0 으로 채워 큰 파일 버퍼를 읽기 전에 메모리를 한 번 더 훑는다. 언리얼 `TArray::SetNumUninitialized` ·
         *          C++20 `make_unique_for_overwrite` 자리다. 초기화가 필요 없는 타입(바이트 · 수)에만 열린다. std 구성의 std::vector 는 초기화를 건너뛸 수 없어 `resize` 다.
         *          기본 구성에서는 `sw::vector` 만 받는다(자체 구현의 private 멤버를 부른다).
         */
        template <typename TVector>
        static void resizeForOverwrite( TVector& list, size_t count )
        {
            using T = typename TVector::value_type;
            static_assert( std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>, "resizeForOverwrite: 초기화 · 소멸이 필요 없는 타입만 됩니다" );
#if defined( SW_ENABLE_STL_CONTAINER )
            list.resize( count );
#else
            list.resizeForOverwrite( count );
#endif
        }

        /**
         * @brief `index` 위치의 원소를 지우고 마지막 원소를 그 위치로 옮깁니다. 순서를 지키지 않는 O(1) 삭제입니다(언리얼 `TArray::RemoveAtSwap`).
         * @details 옮겨 온 원소는 이제 `index` 에 있습니다. 원소가 제 위치를 따로 기억한다면 부르는 쪽이 그것을 고칩니다. 마지막 원소를 지울 때는
         *          옮기지 않습니다. 옮기기는 이동이라 이동만 되는 원소(`unique_ptr`)도 됩니다.
         */
        template <typename TVector>
        static void removeAtSwap( TVector& list, size_t index )
        {
            SW_ASSERT( index < list.size() );
            if ( index + 1 < list.size() )
                list[index] = std::move( list.back() );
            list.pop_back();
        }

        /**
         * @brief `index` 위치의 원소를 지우고 뒤 원소를 한 칸씩 당깁니다. 남은 순서를 지킵니다(언리얼 `TArray::RemoveAt`, Godot `Array::remove_at`).
         * @details `list.erase( list.begin() + static_cast<ptrdiff_t>( index ) )` 를 손으로 적지 않습니다. 순서가 상관없으면 `removeAtSwap` 이 원소를 덜 옮깁니다.
         */
        template <typename TVector>
        static void removeAt( TVector& list, size_t index )
        {
            SW_ASSERT( index < list.size() );
            list.erase( list.begin() + static_cast<ptrdiff_t>( index ) );
        }

        /** @brief 뒤에서 @p maxCount 개만 남기고 앞(오래된 것)을 지웁니다. 0 이하면 비웁니다. */
        template <typename TVector, typename TCount>
        static void keepLast( TVector& list, TCount maxCount )
        {
            static_assert( std::is_integral_v<TCount>, "keepLast: 개수는 정수다" );
            const size_t kept = maxCount > 0 ? static_cast<size_t>( maxCount ) : 0;
            if ( list.size() > kept )
                list.erase( list.begin(), list.begin() + static_cast<ptrdiff_t>( list.size() - kept ) );
        }

        /** @brief 끝에 더하되 길이가 @p maxCount 를 넘지 않게 앞(오래된 것)부터 버립니다. 상한이 1 보다 작으면 1 로 봅니다(새 원소는 늘 남는다). */
        template <typename TVector, typename TCount>
        static void pushKeepingLast( TVector& list, typename TVector::value_type element, TCount maxCount )
        {
            keepLast( list, maxCount > 1 ? static_cast<size_t>( maxCount ) - 1 : size_t{ 0 } );
            list.push_back( std::move( element ) );
        }

        /**
         * @brief 원소가 제 자리 번호를 멤버 @p indexMember 에 기억하는 포인터 목록에서 @p item 을 `removeAtSwap` 으로 지우고 번호를 맞춥니다.
         * @details 끝에서 옮겨 온 원소의 번호를 새 자리로 고치고(nullptr 칸은 건너뜁니다), @p item 의 번호는 @p notRegistered 로 되돌립니다. 부르는 쪽이 @p item 이 그 자리에 있음을 먼저 확인합니다.
         */
        template <typename TVector, typename TElement>
        static void removeAtSwapTracked( TVector& list, TElement& item, uint32 TElement::* indexMember, uint32 notRegistered )
        {
            const uint32 index = item.*indexMember;
            removeAtSwap( list, index );
            if ( index < list.size() && list[index] != nullptr )
                list[index]->*indexMember = index;
            item.*indexMember = notRegistered;
        }

        /** @brief 부호 있는 번호 @p index 가 @p list 의 범위 안인지입니다(언리얼 `TArray::IsValidIndex`). 음수는 범위 밖입니다. 원소를 쓸 때는 `findAt` 이 검사와 색인을 한 번에 한다. */
        template <typename TVector>
        [[nodiscard]] static bool isValidIndex( const TVector& list, int32 index )
        {
            return 0 <= index && static_cast<size_t>( index ) < std::size( list );
        }

        /**
         * @brief 부호 있는 번호 @p index 의 원소 주소입니다. 범위 밖(음수 포함)이면 nullptr 입니다(언리얼 `TArray::IsValidIndex` 뒤 색인을 한 번에).
         * @details 명령 · 저장 바이트 · 데이터에서 온 `int32` 번호를 색인하기 전에 쓴다. `0 <= i && i < static_cast<int32>( size )` 뒤 `static_cast<size_t>` 를 손으로 적지 않는다(검사만 필요하면 `isValidIndex`).
         *          const 배열이면 const 포인터로 나옵니다. 배열은 lvalue 로만 받습니다.
         */
        template <typename TVector>
        [[nodiscard]] static auto findAt( TVector& list, int32 index ) -> decltype( std::addressof( list[0] ) )
        {
            return isValidIndex( list, index ) ? std::addressof( list[static_cast<size_t>( index )] ) : nullptr;
        }

        /**
         * @brief `predicate` 가 true 인 첫 원소의 주소입니다. 없으면 nullptr 입니다(언리얼 `TArray::FindByPredicate`).
         * @details 조건이 둘 이상이라 `findBy` 의 멤버 키로 표현할 수 없는 찾기에 씁니다. 원소가 값인 배열에만 씁니다(포인터 원소는 가리키는 객체가 아니라 원소의 주소가 나온다).
         *          const 배열이면 const 포인터로 나옵니다. 배열은 lvalue 로만 받습니다.
         */
        template <typename TVector, typename TPredicate>
        [[nodiscard]] static auto findIf( TVector& list, TPredicate predicate ) -> decltype( std::addressof( list[0] ) )
        {
            for ( auto& element : list )
            {
                if ( predicate( element ) )
                    return std::addressof( element );
            }
            return nullptr;
        }

        /**
         * @brief `value` 와 같은 첫 원소의 인덱스입니다. 없으면 빈 값입니다(언리얼 `TArray::Find`). `findIndexBy` 는 멤버 키로 찾고, 이것은 원소 값 자체로 찾습니다.
         * @details 번호를 `uint32` 로 들고 다니는 표(본 · 채널 번호)는 `findIndex<uint32>( list, value )` 로 그 형식을 바로 받습니다. 호출부마다 손 루프와 `static_cast` 를 두지 않는다.
         */
        template <typename TIndex = size_t, typename TVector, typename TValue>
        [[nodiscard]] static optional<TIndex> findIndex( const TVector& list, const TValue& value )
        {
            return findIndexIf<TIndex>( list, [&value]( const auto& element )
            { return element == value; } );
        }

        /** @brief `predicate` 가 true 인 첫 원소의 인덱스입니다. 없으면 빈 값입니다(언리얼 `TArray::IndexOfByPredicate`). 조건이 둘 이상이거나 키가 비트 필드라 `findIndexBy` 로 못 쓸 때 씁니다. 찾기 루프는 이 하나다. */
        template <typename TIndex = size_t, typename TVector, typename TPredicate>
        [[nodiscard]] static optional<TIndex> findIndexIf( const TVector& list, TPredicate predicate )
        {
            size_t index = 0;
            for ( const auto& element : list )
            {
                if ( predicate( element ) )
                    return static_cast<TIndex>( index );
                ++index;
            }
            return nullopt;
        }

        /** @brief `predicate` 가 true 인 마지막 원소의 인덱스입니다. 없으면 빈 값입니다(언리얼 `TArray::FindLastByPredicate`). 나중에 올린 것이 이기는 목록(그림자 · 덮어쓰기)에서 쓴다. */
        template <typename TIndex = size_t, typename TVector, typename TPredicate>
        [[nodiscard]] static optional<TIndex> findLastIndexIf( const TVector& list, TPredicate predicate )
        {
            const auto first = std::begin( list );
            for ( size_t index = std::size( list ); index > 0; --index )
            {
                if ( predicate( first[static_cast<ptrdiff_t>( index - 1 )] ) )
                    return static_cast<TIndex>( index - 1 );
            }
            return nullopt;
        }

        /**
         * @brief `value` 와 같은 첫 원소를 지우고 지운 개수(0 또는 1)를 돌려줍니다. 남은 원소의 순서는 지킵니다(언리얼 `TArray::RemoveSingle`).
         * @details 찾아서 지우는 `find` + `erase( it )` 손 코드를 대신합니다. 지운 개수는 알림이라 버려도 됩니다(`[[nodiscard]]` 가 아닙니다). 순서가 상관없으면 `removeSingleSwap` 이 원소를 덜 옮깁니다.
         */
        template <typename TVector, typename TValue>
        static size_t removeSingle( TVector& list, const TValue& value )
        {
            const optional<size_t> index = findIndex( list, value );
            if ( index.has_value() == false )
                return 0;
            removeAt( list, *index );
            return 1;
        }

        /**
         * @brief `value` 와 같은 첫 원소를 `removeAtSwap` 으로 지웁니다(언리얼 `TArray::RemoveSingleSwap`). 찾아서 지웠으면 true 입니다.
         * @details "찾기 → 마지막 원소로 덮기 → pop_back" 을 손으로 적지 않고 이것을 씁니다.
         */
        template <typename TVector, typename TValue>
        [[nodiscard]] static bool removeSingleSwap( TVector& list, const TValue& value )
        {
            const optional<size_t> index = findIndex( list, value );
            if ( index.has_value() == false )
                return false;
            removeAtSwap( list, *index );
            return true;
        }

        /** @brief `value` 와 같은 원소가 있으면 true 입니다(언리얼 `TArray::Contains`). 앞에서부터 선형으로 찾습니다(C 배열도 됩니다). */
        template <typename TVector, typename TValue>
        [[nodiscard]] static bool contains( const TVector& list, const TValue& value )
        {
            for ( const auto& element : list )
            {
                if ( element == value )
                    return true;
            }
            return false;
        }

        /**
         * @brief `value` 와 같은 원소가 없을 때만 끝에 더합니다(언리얼 `TArray::AddUnique`). 더했으면 true 입니다.
         * @details "`contains` 가 아니면 `push_back`" 손 코드를 대신합니다. 앞에서부터 선형으로 찾으므로 짧은 목록에 씁니다(길면 집합을 쓴다).
         *          원소는 `value` 에서 만듭니다(`emplace_back`). 그래서 `vector<string>` 에 `string_view` 를 넣을 때 임시 문자열을 따로 만들지 않습니다.
         *          더했는지는 알림이라 버려도 됩니다(`[[nodiscard]]` 가 아닙니다).
         */
        template <typename TVector, typename TValue>
        static bool addUnique( TVector& list, const TValue& value )
        {
            if ( contains( list, value ) )
                return false;
            list.emplace_back( value );
            return true;
        }

        /**
         * @brief 키 `Member` 가 `value` 와 같은 첫 원소의 인덱스입니다. 없으면 빈 값입니다(언리얼 `TArray::IndexOfByKey`).
         * @details 무효 인덱스 센티넬 대신 `optional` 을 돌려주므로, 확인 없이 `list[index]` 로 쓰는 실수가 컴파일되지 않습니다.
         *          `if ( const auto index = VectorUtil::findIndexBy<&T::_id>( list, id ) ) VectorUtil::removeAtSwap( list, *index );`
         *          이름 → 번호 표가 번호를 `uint32` 로 돌려주면 `findIndexBy<&T::_name, uint32>( list, name )` 입니다.
         */
        template <auto Member, typename TIndex = size_t, typename TVector, typename TValue>
        [[nodiscard]] static optional<TIndex> findIndexBy( const TVector& list, const TValue& value )
        {
            return findIndexIf<TIndex>( list, [&value]( const auto& element )
            { return std::invoke( Member, element ) == value; } );
        }

        /**
         * @brief 키 `Member` 가 `value` 와 같은 첫 원소가 가리키는 객체의 포인터입니다. 없으면 nullptr 입니다(언리얼 `TArray::FindByKey`).
         * @details 원소가 값이면 원소의 주소, 원시 포인터 · `unique_ptr` 이면 가리키는 객체입니다. const 배열이면 값 원소는 const 포인터로 나옵니다.
         *          배열은 lvalue 로만 받습니다(임시 배열 안의 주소를 돌려주지 않도록).
         */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static auto findBy( TVector& list, const TValue& value ) -> decltype( addressOfKeyOwner<Member>( list[0] ) )
        {
            const optional<size_t> index = findIndexBy<Member>( list, value );
            return index.has_value() ? addressOfKeyOwner<Member>( list[*index] ) : nullptr;
        }

        /** @brief 키 `Member` 로 오름차순인 목록에서 `value` 보다 작지 않은 첫 자리입니다(넣을 자리 · 범위의 시작). */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static auto lowerBoundBy( TVector& list, const TValue& value )
        {
            return std::lower_bound( list.begin(), list.end(), value, []( const auto& element, const TValue& key )
            { return std::invoke( Member, element ) < key; } );
        }

        /** @brief 정렬한 목록의 `findBy` 입니다(이분 탐색). 없으면 nullptr 입니다. */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static auto findSortedBy( TVector& list, const TValue& value ) -> decltype( addressOfKeyOwner<Member>( list[0] ) )
        {
            const auto it   = lowerBoundBy<Member>( list, value );
            const bool bHit = it != list.end() && std::invoke( Member, *it ) == value;
            return bHit ? addressOfKeyOwner<Member>( *it ) : nullptr;
        }

        /**
         * @brief 키 `Member` 가 `value` 와 같은 첫 원소를 목록에서 꺼내 돌려줍니다. 남은 순서는 지킵니다. 없으면 빈 값입니다(Godot `Array::pop_at` 을 키로 찾는 꼴).
         * @details "찾기 → 원소를 옮겨 받기 → `erase`" 손 루프를 대신합니다. 꺼낸 원소는 이동으로 받으므로 이동만 되는 원소(`unique_ptr` 을 쥔 항목)도 됩니다.
         *          잠금 안에서 꺼내고 잠금 밖에서 소멸시키는 등록 해제(모듈 콜백 · 프록시)가 이것을 씁니다.
         */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static optional<typename TVector::value_type> extractBy( TVector& list, const TValue& value )
        {
            const optional<size_t> index = findIndexBy<Member>( list, value );
            if ( index.has_value() == false )
                return nullopt;
            optional<typename TVector::value_type> extracted{ std::move( list[*index] ) };
            removeAt( list, *index );
            return extracted;
        }

        /** @brief 키 `Member` 가 `value` 와 같은 첫 원소를 지우고 지운 개수(0 또는 1)를 돌려줍니다. 남은 순서는 지킵니다(`removeSingle` 의 멤버 키 판). 꺼낸 원소가 필요하면 `extractBy` 입니다. */
        template <auto Member, typename TVector, typename TValue>
        static size_t removeSingleBy( TVector& list, const TValue& value )
        {
            const optional<size_t> index = findIndexBy<Member>( list, value );
            if ( index.has_value() == false )
                return 0;
            removeAt( list, *index );
            return 1;
        }

        /** @brief 키 `Member` 가 @p element 의 키와 같은 첫 원소를 @p element 로 바꾸고, 없으면 끝에 덧붙입니다(덮어쓰기 병합 — 언리얼 `TMap::Add` 를 배열 순서로). 그 원소를 돌려줍니다. */
        template <auto Member, typename TVector>
        static typename TVector::value_type& upsertBy( TVector& list, const typename TVector::value_type& element )
        {
            const optional<size_t> index = findIndexBy<Member>( list, std::invoke( Member, element ) );
            if ( index.has_value() )
                return list[*index] = element;
            list.push_back( element );
            return list.back();
        }

        /**
         * @brief 키 `Member` 가 @p value 와 같은 첫 원소를 돌려주고, 없으면 그 키만 채운 기본 원소를 끝에 더해 돌려줍니다(언리얼 `TMap::FindOrAdd` 를 배열 순서로 — id 마다 한 줄인 상태 목록).
         * @details 있던 원소는 건드리지 않는다(`upsertBy` 는 덮어쓴다). 돌려준 참조는 목록에 다음 원소를 더하기 전까지만 쓴다.
         */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static typename TVector::value_type& getOrCreateBy( TVector& list, const TValue& value )
        {
            const optional<size_t> index = findIndexBy<Member>( list, value );
            if ( index.has_value() )
                return list[*index];
            typename TVector::value_type& added = list.emplace_back();
            std::invoke( Member, added )        = value;
            return added;
        }

        /** @brief 키 `Member` 가 `value` 와 같은 원소가 있으면 true 입니다. */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static bool containsBy( const TVector& list, const TValue& value )
        {
            return findIndexBy<Member>( list, value ).has_value();
        }

        /**
         * @brief 키 `Member` 가 @p element 의 키와 같은 원소가 없을 때만 @p element 를 끝에 옮겨 넣습니다. 넣었으면 true 입니다(`addUnique` 의 키 판, 먼저 있던 원소는 그대로다).
         * @details 원소가 `upsertBy` 처럼 값째 만들어진 경우에 쓴다. 넣을 원소를 만드는 일이 부작용을 가지면 "있으면 만들지 않는" 쪽이 맞아 손 코드로 둔다.
         *          @p element 는 오른값 참조라 거절되면 건드리지 않는다(호출자가 잠금 아래에서 거절된 원소를 소멸시키지 않게 한다).
         */
        template <auto Member, typename TVector>
        static bool addUniqueBy( TVector& list, typename TVector::value_type&& element )
        {
            if ( containsBy<Member>( list, std::invoke( Member, element ) ) )
                return false;
            list.push_back( std::move( element ) );
            return true;
        }

        /** @brief 멤버 @p Member 가 @p value 인 원소 수입니다. */
        template <auto Member, typename TVector, typename TValue>
        [[nodiscard]] static int32 countBy( const TVector& list, const TValue& value )
        {
            return ContainerUtil::countIf( list, [&value]( const auto& element )
            { return std::invoke( Member, element ) == value; } ); // 다른 `…By` 와 같이 멤버 함수 키도 받는다
        }

        /**
         * @brief 번호 0 ~ @p count - 1 중 @p isCandidate 가 true 인 것에서 @p computeScore 가 가장 큰 번호를 찾습니다. 동점은 `_bTied` 로 알립니다.
         * @details "후보를 거르고 최고 점수 · 동점을 세는" 손 루프의 공용 몸통이다. 동점일 때 무승부로 둘지 다음 판으로 넘길지는 부르는 쪽이 `_bTied` 로 정한다.
         */
        template <typename TComputeScore, typename TIsCandidate>
        [[nodiscard]] static MaxIndexResult findMaxIndex( int32 count, TComputeScore computeScore, TIsCandidate isCandidate )
        {
            MaxIndexResult                              result;
            std::decay_t<decltype( computeScore( 0 ) )> bestScore{};
            for ( int32 index = 0; index < count; ++index )
            {
                if ( isCandidate( index ) == false )
                    continue;
                const auto score = computeScore( index );
                if ( result._index < 0 || score > bestScore )
                {
                    result._index = index;
                    result._bTied = false;
                    bestScore     = score;
                }
                else if ( score == bestScore )
                {
                    result._bTied = true;
                }
            }
            return result;
        }

        /** @brief 앞의 원소와 같은 첫 원소입니다. 겹침이 없으면 nullptr 입니다. 목록이 짧은 데이터 검사에 쓴다(제곱 시간). */
        template <typename TVector>
        [[nodiscard]] static const typename TVector::value_type* findDuplicate( const TVector& list )
        {
            return findDuplicateProjected( list, []( const auto& element ) -> const auto&
            { return element; } );
        }

        /** @brief 멤버 @p Member 가 앞의 원소와 같은 첫 원소입니다. 겹침이 없으면 nullptr 입니다. 정의 목록의 id 겹침을 찾는다. */
        template <auto Member, typename TVector>
        [[nodiscard]] static const typename TVector::value_type* findDuplicateBy( const TVector& list )
        {
            return findDuplicateProjected( list, []( const auto& element ) -> decltype( auto )
            { return std::invoke( Member, element ); } );
        }

        /**
         * @brief @p index 뒤에 멤버 @p Member 가 `list[index]` 와 같은 원소가 있으면 true 입니다(제곱 시간).
         * @details 정의 검사가 원소를 돌며 "두 번 선언됨" 을 그 원소의 이름으로 알릴 때 쓴다. 겹친 첫 원소 하나만 필요하면 `findDuplicateBy`.
         */
        template <auto Member, typename TVector>
        [[nodiscard]] static bool hasLaterDuplicateBy( const TVector& list, size_t index )
        {
            const auto   first = std::begin( list );
            const size_t count = std::size( list );
            for ( size_t later = index + 1; later < count; ++later )
            {
                if ( std::invoke( Member, first[static_cast<ptrdiff_t>( later )] ) == std::invoke( Member, first[static_cast<ptrdiff_t>( index )] ) )
                    return true;
            }
            return false;
        }

        /**
         * @brief `predicate` 가 true 인 원소를 모두 지우고 지운 개수를 돌려줍니다. 남은 원소의 순서는 지킵니다(erase-remove, C++20 `std::erase_if`).
         * @details `list.erase( std::remove_if( ... ), list.end() )` 에서 `erase` 의 둘째 인자를 빠뜨리면 한 개만 지워지는데도 컴파일됩니다.
         *          그 형태를 손으로 적지 않고 이것을 씁니다. 순서가 상관없으면 `removeAtSwap` 이 원소를 덜 옮깁니다.
         *          지운 개수는 알림이라 버려도 됩니다(`[[nodiscard]]` 가 아닙니다).
         *          `predicate` 는 원소마다 앞에서부터 한 번씩 불리고 원소를 바꿔도 됩니다(`std::remove_if` 는 이 둘을 약속하지 않아 손 압축으로 돈다).
         *          부르는 동안 목록은 반쯤 압축된 상태라 `predicate` 가 같은 목록을 읽어서는 안 됩니다.
         */
        template <typename TVector, typename TPredicate>
        static size_t removeIf( TVector& list, TPredicate predicate )
        {
            size_t keptCount = 0;
            for ( size_t index = 0; index < list.size(); ++index )
            {
                if ( predicate( list[index] ) )
                    continue;
                if ( keptCount != index )
                    list[keptCount] = std::move( list[index] );
                ++keptCount;
            }
            const size_t removeCount = list.size() - keptCount;
            list.erase( list.begin() + static_cast<ptrdiff_t>( keptCount ), list.end() );
            return removeCount;
        }

        /**
         * @brief 같은 원소를 처음 나온 자리만 남기고 지우며 지운 개수를 돌려줍니다. 남은 원소의 순서는 지킵니다(`sortUnique` 는 순서를 바꾼다).
         * @details @p TSeenSet 은 본 원소를 담는 집합 형식입니다(`unordered_set<T>`). 이 헤더가 컨테이너 헤더를 끌어오지 않도록 부르는 쪽이 고른다.
         *          `VectorUtil::removeRepeated<unordered_set<hashed_string>>( list )`.
         */
        template <typename TSeenSet, typename TVector>
        static size_t removeRepeated( TVector& list )
        {
            TSeenSet seen;
            return removeIf( list, [&seen]( const auto& element )
            { return seen.insert( element ).second == false; } );
        }

        /**
         * @brief 표시 배열 @p listMarked 가 0 이 아닌 자리의 원소를 지우고 지운 개수를 돌려줍니다. 남은 원소의 순서는 지킵니다.
         * @details 반복 중에는 표시만 하고 다 돈 뒤 한 번에 지울 때 쓴다(반복 차례가 결과에 드는 곳 · 지우면서 번호를 쓰는 곳). 두 배열의 길이는 같아야 한다.
         */
        template <typename TVector, typename TMarks>
        static size_t removeMarked( TVector& list, const TMarks& listMarked )
        {
            SW_ASSERT( list.size() == listMarked.size() );
            size_t index = 0;
            return removeIf( list, [&listMarked, &index]( const auto& )
            { return listMarked[index++] != 0; } ); // `removeIf` 는 원소마다 앞에서부터 한 번씩 부른다
        }

        /**
         * @brief `predicate` 가 true 인 원소를 모두 목록에서 빼 차례대로 돌려줍니다. 남은 원소의 순서는 지킵니다(`removeIf` 의 꺼내는 판).
         * @details 빼는 일이 끝난 뒤에 돌려받은 원소를 처리하므로, 처리 중 콜백이 같은 목록에 넣거나 지워도 반복이 어긋나지 않습니다.
         *          `predicate` 는 원소마다 앞에서부터 한 번씩 불립니다.
         */
        template <typename TVector, typename TPredicate>
        [[nodiscard]] static TVector extractIf( TVector& list, TPredicate predicate )
        {
            TVector extracted;
            removeIf( list, [&extracted, &predicate]( auto& element )
            {
                if ( predicate( element ) == false )
                    return false;
                extracted.push_back( std::move( element ) );
                return true;
            } );
            return extracted;
        }

        /**
         * @brief `value` 와 같은 원소를 모두 지우고 지운 개수를 돌려줍니다. 남은 원소의 순서는 지킵니다.
         * @details 값 하나를 지우는 `erase( std::remove( ... ), end )` 도 `erase` 의 둘째 인자를 빠뜨리기 쉬워서 이것을 씁니다. 지운 개수는 알림이라 버려도 됩니다.
         */
        template <typename TVector, typename TValue>
        static size_t removeValue( TVector& list, const TValue& value )
        {
            return removeIf( list, [&value]( const auto& element )
            { return element == value; } );
        }

        /**
         * @brief 오름차순(`operator<`)으로 정렬합니다. 같은 원소의 순서는 @p kStability 가 정합니다(`Stable` 이면 원래 순서). C 배열도 받는다.
         * @details 언리얼은 `Algo::Sort` · `Algo::StableSort` 로 이름을 나누지만, 여기는 안정성을 컴파일 때 고르는 템플릿 인자 하나로 둔다(`sort<SortStability::Stable>`).
         */
        template <SortStability kStability = SortStability::Unstable, typename TVector>
        static void sort( TVector& list )
        {
            sortRange<kStability>( std::begin( list ), std::end( list ) );
        }
        /** @brief `compare` 로 정렬합니다. 같은 원소의 순서는 @p kStability 가 정합니다. C 배열도 받는다. */
        template <SortStability kStability = SortStability::Unstable, typename TVector, typename TCompare>
        static void sort( TVector& list, TCompare compare )
        {
            sortRange<kStability>( std::begin( list ), std::end( list ), compare );
        }
        /**
         * @brief [@p first, @p last) 부분만 오름차순으로 정렬합니다. 앞에 쌓인 몫은 두고 이번에 덧붙인 꼬리만 정렬한다(`outList` 계약).
         * @details 목록 판(`sort( list )`)과 이름을 나눈 이유: 인자 둘인 `sort( first, last )` 는 `sort( list, compare )` 와 모호하다.
         */
        template <SortStability kStability = SortStability::Unstable, typename TIterator>
        static void sortRange( TIterator first, TIterator last )
        {
            sortRange<kStability>( first, last, std::less<>{} );
        }
        /**
         * @brief [@p first, @p last) 부분만 `compare` 로 정렬합니다. 같은 원소의 순서는 @p kStability 가 정합니다.
         * @details 안정 정렬은 이미 차례대로면 그대로 둔다 — `std::stable_sort` 는 정렬된 입력에도 임시 버퍼(원소 절반)를 잡고, 프레임마다 정렬하는 목록(데칼 · 그리기 차례)은
         *          대개 지난 프레임 차례 그대로다. 결과는 같다(정렬된 입력의 안정 정렬은 입력 그대로다).
         */
        template <SortStability kStability = SortStability::Unstable, typename TIterator, typename TCompare>
        static void sortRange( TIterator first, TIterator last, TCompare compare )
        {
            if constexpr ( kStability == SortStability::Stable )
            {
                if ( std::is_sorted( first, last, compare ) == false )
                    std::stable_sort( first, last, compare );
            }
            else
            {
                std::sort( first, last, compare );
            }
        }
        /** @brief 순서를 뒤집습니다. */
        template <typename TVector>
        static void reverse( TVector& list )
        {
            std::reverse( std::begin( list ), std::end( list ) );
        }
        /** @brief 모든 원소가 `predicate` 를 만족하면 true 입니다. 빈 목록은 true 입니다(`ContainerUtil::containsIf` 는 빈 목록에서 false). 앞에서부터 보다가 첫 false 에서 멈춥니다. */
        template <typename TVector, typename TPredicate>
        [[nodiscard]] static bool allOf( const TVector& list, TPredicate predicate )
        {
            return std::all_of( std::begin( list ), std::end( list ), predicate );
        }

        /**
         * @brief 오름차순(`operator<`)으로 정렬하고 같은(`operator==`) 이웃을 하나만 남깁니다.
         * @details 불안정 정렬이라 같은 원소 가운데 어느 것이 남는지 정하지 않는다. 값 전체가 같으면 상관없고, 키만 같은 원소 중 앞의 것을 남겨야 하면
         *          `sort<SortStability::Stable>( list, compare )` 뒤에 이웃 중복을 지운다.
         */
        template <typename TVector>
        static void sortUnique( TVector& list )
        {
            if ( std::is_sorted( list.begin(), list.end() ) == false ) // 프레임마다 부르는 곳의 목록은 대개 이미 오름차순이다
                std::sort( list.begin(), list.end() );
            list.erase( std::unique( list.begin(), list.end() ), list.end() );
        }

        /**
         * @brief `compare` 로 정렬하고 `compare` 가 같다고 보는 이웃을 하나만 남깁니다(`sortUnique( list, Ascending<&T::_id>{} )`).
         * @details 같음은 `compare` 에서 끌어냅니다(어느 쪽도 앞이 아니면 같다). 정렬 기준과 중복 기준이 어긋날 수 없습니다.
         */
        template <typename TVector, typename TCompare>
        static void sortUnique( TVector& list, TCompare compare )
        {
            std::sort( list.begin(), list.end(), compare );
            const auto isEquivalent = [&compare]( const auto& lhs, const auto& rhs )
            // 어느 쪽도 앞이 아니면 같다 — 일부러 두 차례로 견준다
            { return compare( lhs, rhs ) == false && compare( rhs, lhs ) == false; };
            list.erase( std::unique( list.begin(), list.end(), isEquivalent ), list.end() );
        }
    };
} // namespace sw
