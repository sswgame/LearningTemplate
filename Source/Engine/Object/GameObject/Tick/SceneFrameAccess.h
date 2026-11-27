/**
 * @file SceneFrameAccess.h
 * @brief 프레임 시스템(`ISceneFrameSystem`)이 씬 데이터의 어떤 종류를 읽고 쓰는지 말하는 선언의 형식입니다. 종류는 표(`SceneDataKindList.xxx`)의 줄입니다.
 * @details 프레임 시스템은 붙인 순서가 의미입니다(겹치는 접근은 그 순서로 돈다). 그 순서가 뜻을 갖는 곳(쓰는 시스템이 먼저, 읽는 시스템이 나중)을 코드로 말하는 것이 이 선언이고,
 *          `GameObjectManager::addFrameSystem` 이 읽는 시스템 뒤에 쓰는 시스템을 붙이는 등록을 거절합니다. 같은 선언이 나중에 시스템을 병렬로 돌릴 때
 *          "서로 겹치는 접근이 없는 것끼리만 같이 돈다" 의 입력입니다(`FrameSystemParallelPlan` 이 파도로 묶고 `runFrameStepFrameSystems` 가 병렬 시스템(`ISceneParallelFrameSystem`)을 워커로 보낸다 — 워커에서 돌지는 선언이 아니라 서명이 정한다).
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Foundation/EnumUtil.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include <initializer_list>

namespace sw
{
    /** @brief 프레임 시스템이 읽고 쓰는 씬 데이터의 종류입니다. 값은 표의 줄 순서입니다. */
    enum class SceneDataKind : uint8
    {
#define SW_SCENE_DATA_KIND( Name ) Name,
#include "Engine/Object/GameObject/Tick/SceneDataKindList.xxx"
#undef SW_SCENE_DATA_KIND
        Count
    };

    /** @brief 종류 이름(표의 식별자)입니다. 범위 밖이면 "Unknown" 입니다. */
    constexpr const utf8* getSceneDataKindName( SceneDataKind kind )
    {
        constexpr auto kArrName = makeKeyedEnumTable<SceneDataKind, const utf8*>( {
#define SW_SCENE_DATA_KIND( Name ) { SceneDataKind::Name, #Name },
#include "Engine/Object/GameObject/Tick/SceneDataKindList.xxx"
#undef SW_SCENE_DATA_KIND
        } );
        return kind < SceneDataKind::Count ? kArrName[kind] : "Unknown";
    }

    /** @brief `SceneDataKind` 의 집합입니다(비트 하나가 종류 하나). */
    class SceneDataKindSet
    {
    public:
        static_assert( static_cast<uint32>( SceneDataKind::Count ) <= 64, "SceneDataKindSet holds 64 kinds - widen _bits before adding a 65th line to SceneDataKindList.xxx" );

        constexpr SceneDataKindSet()
            : _bits{ 0 }
        {
        }

        constexpr SceneDataKindSet( std::initializer_list<SceneDataKind> listKind )
            : _bits{ 0 }
        {
            for ( const SceneDataKind kind : listKind )
            {
                _bits |= toBit( kind );
            }
        }

        constexpr bool contains( SceneDataKind kind ) const { return ( _bits & toBit( kind ) ) != 0; }
        constexpr bool isEmpty() const { return _bits == 0; }
        /** @brief 두 집합에 함께 든 종류만 모읍니다. */
        constexpr SceneDataKindSet intersect( const SceneDataKindSet& other ) const
        {
            SceneDataKindSet result;
            result._bits = _bits & other._bits;
            return result;
        }
        /** @brief 집합에 든 값이 가장 작은 종류입니다. 비어 있으면 `Count` 입니다. */
        constexpr SceneDataKind getFirstKind() const
        {
            for ( uint32 index = 0; index < static_cast<uint32>( SceneDataKind::Count ); ++index )
            {
                if ( ( _bits & ( uint64{ 1 } << index ) ) != 0 )
                    return static_cast<SceneDataKind>( index );
            }
            return SceneDataKind::Count;
        }

    private:
        static constexpr uint64 toBit( SceneDataKind kind ) { return EnumUtil::bit<uint64>( kind ); }

        uint64 _bits;
    };
} // namespace sw

namespace sw
{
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
        SceneDataKindSet _writes{};
        SceneDataKindSet _reads{};
        SceneDataKindSet _readsPrevious{};

        /** @brief 세 집합으로 접근 선언을 만듭니다. 등록 매크로의 인자처럼 쉼표가 괄호 밖에 나오면 안 되는 자리에서 씁니다(`SW_SCENE_SUBSYSTEM`). */
        [[nodiscard]] static constexpr SceneFrameAccess make( SceneDataKindSet writes, SceneDataKindSet reads, SceneDataKindSet readsPrevious )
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
