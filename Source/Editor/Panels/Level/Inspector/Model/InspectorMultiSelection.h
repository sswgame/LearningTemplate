/**
 * @file InspectorMultiSelection.h
 * @brief 인스펙터가 여러 오브젝트를 고른 상태에서 화면 없이 정하는 일입니다(ImGui 없음). 그리기는 `InspectorPanel::drawMultiSelection` 입니다.
 * @details 공통 컴포넌트 모으기는 `EditorMultiEditGroup`, 프로퍼티 쓰기는 속성 그리드의 편집 요청(`PropertyEditRequest`)이 맡고, 여기는 그 위의 활성 칸 · 태그 · 공통 아닌 컴포넌트 수 ·
 *          혼합 판정입니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"

namespace sw
{
    struct PropertyInfo;

    class Component;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    struct EditorMultiEditGroup;

    /** @brief 다중 선택 판단 묶음입니다. @p listObject 는 선택 순서이고 첫 원소가 주 선택이며 널이 없습니다(`EditorSelectionSubsystem::getSelectedObjects`). */
    struct InspectorMultiSelection
    {
        /** @brief 다중 선택의 Active 칸에 보일 값입니다. */
        struct ActiveState
        {
            bool _bActive{ false };
            bool _bMixed{ false };
        };

        /** @brief 선택이 가진 태그 한 줄입니다. */
        struct TagRow
        {
            TagID  _tag{};
            uint32 _objectCount{ 0 }; ///< 이 태그를 가진 선택 오브젝트 수. 선택 수보다 작으면 혼합이다
        };

        /** @brief 모든 오브젝트의 활성 비트를 @p bActive 로 바꿉니다. 바뀐 오브젝트들을 되돌리기 한 번으로 묶고, 이미 그 값인 오브젝트는 기록하지 않습니다. */
        static void applyActive( const vector<GameObject*>& listObject, bool bActive );
        /** @brief 선택이 가진 태그를 겹치지 않게 이름순으로 @p outListRow 에 채웁니다(비우고 채운다). 단일 선택의 태그 줄도 오브젝트 하나로 부릅니다. */
        static void collectTags( const vector<GameObject*>& listObject, vector<TagRow>& outListRow );
        /**
         * @brief 모든 오브젝트에 태그 @p tag 를 붙이거나(@p bAdd) 뗍니다. 다른 태그는 그대로다.
         *        바뀐 오브젝트들을 되돌리기 한 번으로 묶고, 이미 그 상태인 오브젝트는 기록하지 않습니다.
         */
        static void applyTag( const vector<GameObject*>& listObject, TagID tag, bool bAdd );
        /**
         * @brief 주 선택의 컴포넌트 중 공통 목록(@p listCommon)에 타입이 없는 것의 수입니다.
         * @details 공통 타입의 두 번째 컴포넌트는 세지 않는다 — "모든 오브젝트에 있지 않은 컴포넌트" 를 보이는 수라서, 같은 타입이 둘이어도 그 타입은 모두에게 있다.
         */
        static size_t countUnsharedComponents( const GameObject& primary, const vector<EditorMultiEditGroup>& listCommon );
    };

    /**
     * @brief 값 N 개가 첫 값(0 번)과 모두 같은지를 여러 gather 에 나눠 알아냅니다. 첫 바퀴는 모든 프로퍼티가 나눠 쓰는 프레임 몫(`kFirstScanValuesPerFrame`)만큼씩, 그 뒤는 `step` 의 몫만큼씩 견줍니다.
     * @details 값 변경을 알리는 통로가 하나가 아니라(콘솔 · 플레이 · 직접 쓰기) 무효화만으로는 못 지킨다. 그래서 혼합이면 달랐던 값 하나만 다시 보고
     *          (같아졌으면 첫 바퀴부터 다시), 모두 같았으면 `computeValuesPerStep` 개씩 돌며 본다. 상용 엔진(언리얼 디테일 · 유니티 인스펙터)은 매번 전부 견준다.
     *          첫 바퀴가 끝나기 전의 답은 "혼합 아님" 이다. 8000 개를 고르고 프로퍼티가 7 개면 14 프레임 안에 끝난다(한 프레임에 전부 견주면 3.8 ms 였다).
     *          shortcut: 알림 없이 바뀐 값의 혼합 표시는 N / 한 step 의 몫 gather 까지 늦다(프로퍼티 8 개 · 8000 개면 250). 값 변경 세대가 생기면 그것으로 `reset` 한다.
     */
    struct InspectorMixedScan
    {
        static constexpr uint32 kValuesPerFrame   = 256; ///< 한 프레임의 `updateMixedValues` 가 나눠 쓰는 비교 수
        static constexpr uint32 kMinValuesPerStep = 16;  ///< 프로퍼티가 많아도 `step` 하나가 보는 최소 수
        /** @brief 한 프레임의 첫 바퀴들이 모두 합쳐 견주는 수입니다. 비교 하나가 0.07 ~ 0.13 us 라(panels 부하의 `inspector.mixed` 가 8192 번에 최대 1.1 ms) 0.6 ms 안이다. */
        static constexpr uint32 kFirstScanValuesPerFrame = 4096;

        uint32 _cursor{ 1 };
        uint32 _differIndex{ 0 }; ///< 0 번과 달랐던 값의 번호. 0 이면 혼합이 아니다
        bool   _bScannedAll{ false };

        /**
         * @brief 한 프레임에 `step` 을 @p stepCount 번 부를 때 하나의 몫입니다.
         * @details 결정적 실행에서도 같다. 커서가 차례대로 정한 수만 보고 워커 · 벽시계가 끼지 않아, 같은 입력이면 같은 프레임에 같은 답이 나온다(`FrameCountLimit` 을 쓰지 않는 까닭).
         */
        static uint32 computeValuesPerStep( uint32 stepCount );

        /** @brief 첫 바퀴부터 다시 견줍니다(대상이 바뀌었을 때). */
        void reset() { *this = InspectorMixedScan{}; }

        /**
         * @brief 활성 칸의 값을 읽습니다. 자기 비트(`GameObject::isActiveSelf`)를 봅니다 — 꺼진 부모 아래의 자식은 켜져 있습니다(단일 선택의 칸과 같다).
         *        이 객체는 같은 목록에 다시 씁니다.
         */
        InspectorMultiSelection::ActiveState updateActiveState( const vector<GameObject*>& listObject );
        /** @brief 프로퍼티 @p prop 의 값이 @p listComponent 사이에서 다르면 true 입니다. 이 객체는 같은 목록 · 프로퍼티에 다시 씁니다.
         *         @p inoutFirstScanLeft 는 이번 프레임에 첫 바퀴가 더 견줄 수 있는 수입니다(프레임마다 `kFirstScanValuesPerFrame` 로 채워 모든 프로퍼티가 나눠 쓴다). */
        bool updateMixedValues( const PropertyInfo& prop, const vector<Component*>& listComponent, uint32 valuesPerStep, uint32& inoutFirstScanLeft );

    private:
        /**
         * @brief @p isDifferent( index ) 는 index 번 값이 0 번과 다르면 true 입니다. 값 @p count 개 가운데 다른 것이 있다고 알고 있으면 true 입니다.
         *        첫 바퀴는 @p inoutFirstScanLeft 에서 쓴 만큼 빼며 보고, 그 뒤에는 @p valuesPerStep 개만 봅니다.
         */
        template <typename Predicate>
        bool step( uint32 count, uint32 valuesPerStep, uint32& inoutFirstScanLeft, Predicate&& isDifferent )
        {
            if ( _differIndex != 0 )
            {
                if ( _differIndex < count && isDifferent( _differIndex ) )
                    return true;
                reset(); // 달랐던 값이 같아졌다 — 다른 값이 더 있는지 첫 바퀴부터 다시 본다
            }
            if ( count < 2 )
                return false;
            if ( _bScannedAll == false )
            {
                for ( ; _cursor < count && inoutFirstScanLeft > 0; ++_cursor )
                {
                    --inoutFirstScanLeft;
                    if ( isDifferent( _cursor ) )
                    {
                        _differIndex = _cursor;
                        return true;
                    }
                }
                _bScannedAll = _cursor >= count;
                return false;
            }
            const uint32 budget = MathUtil::min( valuesPerStep, count - 1 );
            for ( uint32 compared = 0; compared < budget; ++compared )
            {
                if ( _cursor >= count )
                    _cursor = 1;
                if ( isDifferent( _cursor ) )
                {
                    _differIndex = _cursor;
                    return true;
                }
                ++_cursor;
            }
            return false;
        }
    };
} // namespace sw::editor
