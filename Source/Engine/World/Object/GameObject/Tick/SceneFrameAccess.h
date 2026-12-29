/**
 * @file SceneFrameAccess.h
 * @brief 프레임 시스템(`ISceneFrameSystem`)이 씬 데이터의 어떤 종류를 읽고 쓰는지 말하는 선언의 형식입니다. 종류는 `SceneDataType` 의 열거자입니다.
 * @details 프레임 시스템은 붙인 순서가 의미입니다(겹치는 접근은 그 순서로 돈다). 그 순서가 뜻을 갖는 곳(쓰는 시스템이 먼저, 읽는 시스템이 나중)을 코드로 말하는 것이 이 선언이고,
 *          `GameObjectManager::addFrameSystem` 이 읽는 시스템 뒤에 쓰는 시스템을 붙이는 등록을 거절합니다. 같은 선언이 나중에 시스템을 병렬로 돌릴 때
 *          "서로 겹치는 접근이 없는 것끼리만 같이 돈다" 의 입력입니다(`SceneFrameSystemList::ParallelPlan` 이 파도로 묶고 `GameObjectManager::runFrameStep` 의 FrameSystems 칸 가 병렬 시스템(`ISceneParallelFrameSystem`)을 워커로 보낸다 — 워커에서 돌지는 선언이 아니라 서명이 정한다).
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <initializer_list>

namespace sw
{
    /**
     * @brief 프레임 시스템이 읽고 쓰는 씬 데이터의 종류입니다. 이름은 `EnumNameCache::getEnumName` 으로 읽습니다.
     * @details 시스템 사이의 의존을 말하는 거친 단위입니다. "이 데이터를 쓰는 시스템이 먼저 돌아야 읽는 시스템이 맞는 값을 본다" 가 말이 되는 덩어리로 자릅니다.
     *          컴포넌트 안에서만 쓰는 값(정의 에셋 · 자기 상태)과 엔진 밖의 입력(`InputSubsystem` · `UISubsystem`)은 종류가 아닙니다.
     *          새 종류는 아무 시스템도 건드리지 않는 것으로 시작하므로, 그 종류를 읽거나 쓰는 기존 시스템의 `getFrameAccess` 는 종류를 더한 사람이 고칩니다.
     *          언리얼 Mass 프로세서의 fragment 읽기 · 쓰기 요구, 유니티 잡 시스템의 읽기 전용 · 읽기 쓰기 접근과 같은 자리입니다.
     */
    ENUM()
    enum class SceneDataType : uint8
    {
        Structure,     ///< 오브젝트 · 컴포넌트의 생성 · 파괴와 등록부(`ComponentRegistry`). 만들고 지우거나 목록을 훑는 일
        Transform,     ///< 씬 컴포넌트의 로컬 · 월드 자리(읽기 · `setWorldTransform` 같은 쓰기)
        AnimatorState, ///< 애니메이터의 재생 상태(재생할 클립 · 속도 · 시각 · 워프 목표 · 외부 알림 입력). 포즈 자체는 `Animation` 단계가 만든다
        ControlIntent, ///< 폰의 이번 틱 의도 · 조종 회전 · 빙의 관계
        Navigation,    ///< 내비게이션 에이전트의 목적지 · 이동 상태 · 속도
        SpatialIndex,  ///< 씬 공간 색인의 격자(`SceneSpatialGridSubsystem`). 항목을 가진 컴포넌트가 올리고 빼며, 읽는 쪽은 질의만 한다
        HitRecord,     ///< 서버 근접 스윕 기록 장부(`MeleeSweepHistory`)
        Count,
    };

    /**
     * @struct SceneFrameAccess
     * @brief 프레임 시스템 하나가 `runMain` · `runOnAnyThread` 에서 하는 일의 접근 선언입니다. 시스템 밖(컴포넌트 틱 · 다른 단계)이 하는 일은 적지 않습니다.
     * @details 세 집합은 이렇게 가릅니다. 어느 집합에도 없는 종류는 그 시스템이 건드리지 않는다는 선언입니다.
     *          - `_writes`: 바꾸는 종류. 만들고 지우는 것(`Structure`)도 쓰기입니다. 확신이 없으면 쓰기로 적습니다(읽기보다 보수적).
     *          - `_reads`: 이번 프레임에 앞서 붙은 시스템이 쓴 값을 본 뒤여야 하는 읽기. 이 종류를 쓰는 시스템이 자기보다 뒤에 붙으면 등록을 거절합니다.
     *          - `_readsPrevious`: 지난 프레임의 값이어도 맞는 읽기(다른 단계가 만든 값을 읽거나, 한 프레임 늦어도 되는 색인 · 위치). 순서를 따지지 않지만
     *            병렬로 돌릴 때는 `_reads` 와 같이 쓰기와 겹치면 같이 돌 수 없습니다.
     *          같은 종류를 쓰는 시스템이 둘 이상이면 붙인 순서가 뜻이므로 거절하지 않습니다(어느 쪽이 나중에 쓰는지가 결과입니다).
     */
    struct SceneFrameAccess
    {
        /** @brief `SceneDataType` 의 집합입니다(비트 하나가 종류 하나). */
        class DataTypeSet
        {
        public:
            static_assert( kEnumCount<SceneDataType> <= 64, "SceneDataTypeSet holds 64 types - widen _bits before adding a 65th SceneDataType" );

            constexpr DataTypeSet()
                : _bits{ 0 }
            {
            }

            constexpr DataTypeSet( std::initializer_list<SceneDataType> listType )
                : _bits{ 0 }
            {
                for ( const SceneDataType type : listType )
                {
                    _bits |= toBit( type );
                }
            }

            constexpr bool contains( SceneDataType type ) const { return ( _bits & toBit( type ) ) != 0; }
            constexpr bool isEmpty() const { return _bits == 0; }
            /** @brief 두 집합에 함께 든 종류만 모읍니다. */
            constexpr DataTypeSet intersect( const DataTypeSet& other ) const
            {
                DataTypeSet result;
                result._bits = _bits & other._bits;
                return result;
            }
            /** @brief 집합에 든 값이 가장 작은 종류입니다. 빈 집합이면 비어 있습니다. */
            [[nodiscard]] optional<SceneDataType> findFirstType() const
            {
                for ( const SceneDataType type : EnumRange<SceneDataType>{} )
                {
                    if ( ( _bits & toBit( type ) ) != 0 )
                        return type;
                }
                return nullopt;
            }

        private:
            static constexpr uint64 toBit( SceneDataType type ) { return EnumUtil::bit<uint64>( type ); }

            uint64 _bits;
        };

        DataTypeSet _writes{};
        DataTypeSet _reads{};
        DataTypeSet _readsPrevious{};

        /** @brief 세 집합으로 접근 선언을 만듭니다. 등록 매크로의 인자처럼 쉼표가 괄호 밖에 나오면 안 되는 자리에서 씁니다(`SW_SCENE_SUBSYSTEM`). */
        [[nodiscard]] static constexpr SceneFrameAccess make( DataTypeSet writes, DataTypeSet reads, DataTypeSet readsPrevious )
        {
            return SceneFrameAccess{ writes, reads, readsPrevious };
        }

        /**
         * @brief 앞 시스템(이 선언, 붙은 순서가 앞)과 뒤 시스템(@p later)이 같이 돌 수 없는지 돌려줍니다.
         * @details 한쪽이 쓰는 종류를 다른 쪽이 읽거나(`_reads` · `_readsPrevious`) 쓰면 겹칩니다. 둘 다 읽기만 하는 종류는 겹치지 않습니다.
         */
        [[nodiscard]] SW_API bool hasConflictWith( const SceneFrameAccess& later ) const;
    };
} // namespace sw
