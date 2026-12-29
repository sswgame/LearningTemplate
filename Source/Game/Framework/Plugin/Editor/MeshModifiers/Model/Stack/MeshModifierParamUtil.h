/**
 * @file MeshModifierParamUtil.h
 * @brief 패널이 매개변수를 편집할 때 쓰는 순수 로직입니다(ImGui 없음 — EngineTest 가 테스트합니다).
 * @details NumberList 의 행 수 · 행 추가와 열 선언 검사, 목록 항목 연산(복제 · 삭제 · 위아래 — 곡선 · 참조 · 모디파이어 목록과 숫자 표의 행이 한 벌),
 *          구역 순서 계산을 둡니다.
 *          곡선 매개변수는 엔진 공용 곡선 편집기와 같은 `FloatCurve` 를 그대로 든다(보간 · 접선 포함) - 어댑터가 따로 없다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;
} // namespace sw

namespace sw::editor
{
    struct MeshModifierListColumn;
    struct MeshModifierParamDef;

    /** @brief 목록 항목 한 줄에서 눌린 단추입니다. 패널은 목록을 다 그린 뒤에 이 동작 하나를 적용합니다. */
    ENUM()
    enum class MeshModifierListActionType : uint8
    {
        None,
        Added, ///< 패널이 끝에 항목을 이미 붙였다(상한은 패널이 확인) - 적용할 것은 없고 목록이 바뀌었음만 알린다
        MoveUp,
        MoveDown,
        Duplicate,
        Remove,
    };

    /** @brief 목록 항목 동작 하나와 그 항목 번호입니다. */
    struct MeshModifierListAction
    {
        MeshModifierListActionType _type{ MeshModifierListActionType::None };
        size_t                     _index{ 0 };
    };

    /** @brief 패널 매개변수 편집의 순수 도우미입니다. */
    struct MeshModifierParamUtil
    {
        /** @brief 열 선언을 표에 쓸 수 있으면 true 입니다 — 열이 하나 이상이고 Combo 는 이름이 하나 이상입니다(너비 합은 `withColumns` 가 `_stride` 로 둔다). */
        static bool isColumnLayoutValid( const MeshModifierParamDef& def );
        /** @brief '\0' 으로 나눈 이름 목록의 이름 수입니다. nullptr 이면 0 입니다. */
        static uint32 getComboItemCount( const utf8* pComboItems );
        /** @brief 행 수입니다(남는 원소는 세지 않습니다). 행 원소 수는 선언의 `getSafeStride` 다. */
        static size_t getRowCount( const vector<float32>& listNumber, const MeshModifierParamDef& def );

        /** @brief 0 으로 채운 행 하나를 끝에 붙입니다. */
        static void appendRow( vector<float32>& inoutListNumber, const MeshModifierParamDef& def );

        // 항목 연산은 곡선 · 참조 · 모디파이어 목록(항목 = 원소 1 개)과 숫자 표(항목 = 행 = 원소 stride 개)가 한 벌이다.
        // 항목 크기만 인자로 받으면 되므로 열거 `switch` 와 범위 · 상한 규칙을 목록 종류마다 따로 두지 않는다.
        /** @brief 항목 수 상한이 없을 때 `duplicateItem` · `applyListAction` 의 @p maxCount 입니다. */
        static constexpr size_t kUnlimitedCount = std::numeric_limits<size_t>::max();

        /** @brief 목록의 @p index 번째 항목(원소 @p stride 개, 1 이상)을 지웁니다. 범위 밖이면 false 이고 목록은 그대로입니다. */
        template <typename TElement>
        [[nodiscard]] static bool removeItem( vector<TElement>& inoutList, size_t index, size_t stride = 1 )
        {
            SW_ASSERT( stride > 0 );
            if ( index >= inoutList.size() / stride )
                return false;
            const auto itFirst = inoutList.begin() + static_cast<ptrdiff_t>( index * stride );
            inoutList.erase( itFirst, itFirst + static_cast<ptrdiff_t>( stride ) );
            return true;
        }
        /** @brief 항목 @p index 와 그 위 항목을 바꿉니다. 첫 항목이거나 범위 밖이면 false 입니다. */
        template <typename TElement>
        [[nodiscard]] static bool moveItemUp( vector<TElement>& inoutList, size_t index, size_t stride = 1 )
        {
            SW_ASSERT( stride > 0 );
            if ( index == 0 || index >= inoutList.size() / stride )
                return false;
            for ( size_t element = 0; element < stride; ++element )
            {
                std::swap( inoutList[( index - 1 ) * stride + element], inoutList[index * stride + element] );
            }
            return true;
        }
        /** @brief 항목 @p index 와 그 아래 항목을 바꿉니다. 마지막 항목이거나 범위 밖이면 false 입니다(아래 항목을 위로 올리는 것과 같다). */
        template <typename TElement>
        [[nodiscard]] static bool moveItemDown( vector<TElement>& inoutList, size_t index, size_t stride = 1 )
        {
            return moveItemUp( inoutList, index + 1, stride );
        }

        /**
         * @brief 눌린 동작을 목록에 적용합니다. 목록이 바뀌었으면 true 입니다(`Added` 는 늘 true, `None` 은 false, 범위 밖 · 상한 초과 동작은 false).
         * @param maxCount 복제가 넘으면 안 되는 항목 수 상한입니다(`kUnlimitedCount`).
         * @param stride 항목 하나의 원소 수(1 이상)입니다. 숫자 표는 행 원소 수(`MeshModifierParamDef::getSafeStride`), 그 밖은 1 입니다.
         */
        template <typename TElement>
        [[nodiscard]] static bool applyListAction( const MeshModifierListAction& action, vector<TElement>& inoutList, size_t maxCount, size_t stride = 1 )
        {
            switch ( action._type )
            {
                case MeshModifierListActionType::None:
                {
                    return false;
                }
                case MeshModifierListActionType::Added:
                {
                    return true;
                }
                case MeshModifierListActionType::MoveUp:
                {
                    return moveItemUp( inoutList, action._index, stride );
                }
                case MeshModifierListActionType::MoveDown:
                {
                    return moveItemDown( inoutList, action._index, stride );
                }
                case MeshModifierListActionType::Duplicate:
                {
                    return duplicateItem( inoutList, action._index, maxCount, stride );
                }
                case MeshModifierListActionType::Remove:
                {
                    return removeItem( inoutList, action._index, stride );
                }
            }
            return false;
        }

        /**
         * @brief 오브젝트가 참조 걸러 보기(컴포넌트 타입 이름)를 통과하면 true 입니다. 걸러 보기가 없으면 늘 true 입니다.
         * @details 등록된 타입이면 파생까지 맞춘다(`TypeInfo::isDerivedFrom`) - `MeshComponent` 걸러 보기가 `SkeletalMeshComponent` 도 잡는다.
         *          타입을 못 찾으면 이름 그대로(`findComponentByTypeName`) 본다.
         */
        static bool matchesComponentHint( const GameObject& object, const utf8* pComponentHint );

        /**
         * @brief 매개변수 선언 목록의 구역 이름을 처음 나온 순서로 모읍니다. 구역 없는 매개변수가 있으면 빈 글이 맨 앞입니다.
         * @details 패널은 이 순서로 구역을 그리고, 구역마다 선언 순서대로 매개변수를 그린다. 이름은 선언의 정적 글(`_pGroup`)을 그대로 가리켜 '\0' 으로 끝난다 —
         *          `string_view` 목록으로 내면 그 보장이 형식에서 사라져 위젯에 넘길 때 주석으로만 남는다.
         */
        static void makeGroupOrder( const vector<MeshModifierParamDef>& listDef, vector<const utf8*>& outListGroup );
        /** @brief 매개변수가 구역 @p group(빈 글은 구역 없음)에 속하면 true 입니다. */
        static bool isInGroup( const MeshModifierParamDef& def, string_view group );

    private:
        /** @brief 항목 @p index 를 바로 아래에 복제합니다. 범위 밖이거나 항목 수가 @p maxCount 에 이미 찼으면 false 입니다. */
        template <typename TElement>
        [[nodiscard]] static bool duplicateItem( vector<TElement>& inoutList, size_t index, size_t maxCount, size_t stride = 1 )
        {
            SW_ASSERT( stride > 0 );
            const size_t count = inoutList.size() / stride;
            if ( index >= count || count >= maxCount )
                return false;
            const auto       itFirst = inoutList.begin() + static_cast<ptrdiff_t>( index * stride );
            vector<TElement> copy( itFirst, itFirst + static_cast<ptrdiff_t>( stride ) ); // insert 가 재할당해도 원본을 읽도록 먼저 복사한다
            inoutList.insert( itFirst + static_cast<ptrdiff_t>( stride ), copy.begin(), copy.end() );
            return true;
        }
    };
} // namespace sw::editor
