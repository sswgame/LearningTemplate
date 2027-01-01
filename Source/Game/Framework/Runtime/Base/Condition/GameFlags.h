/**
 * @file GameFlags.h
 * @brief 월드 상태 플래그와 그 위의 작은 조건식을 정의합니다.
 * @details 플래그는 이름에서 정수로 가는 표이고 bool 은 0 과 1 이다. 조건식은 `hasKey && !doorOpen`, `count>=3` 같은 모양이다.
 *          지역 잠금(`AreaGraph`), 대화 분기, 퀘스트 조건이 같은 조건식을 읽는다.
 *          판 · 파티 · 플레이어의 몫은 저마다 이 표 하나이고, 어느 표인지는 플래그 선언(`FlagScope`)이 정한다(`IGameFlagsOwner::findScopedFlags`).
 *          세이브는 이름 순 목록으로 내보내므로 늘 같은 순서로 적힌다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ConditionExpr;
    class GameplayContext;
    class WorldSubsystem;
    struct ConditionNameResolver;

    /** @brief 세이브용 플래그 하나입니다. 세이브 타입이 `vector<GameFlagEntry>` PROPERTY 로 싣고, `GameFlags::fillEntries` 가 이름 순으로 채웁니다. */
    REFLECT()
    struct SW_GAME_API GameFlagEntry
    {
        REFLECT_BODY();

        PROPERTY( FlagUse = "ReadSet" )
        FlagName _name{}; ///< 선언 표의 플래그(세이브 글은 표 철자, 표에 없는 이름은 상태 읽기가 경고하고 버린다 — `GameFlags::serializeState`)
        PROPERTY()
        int32 _value{ 0 };
    };

    /**
     * @class GameFlags
     * @brief 이름에서 정수로 가는 플래그 표입니다. 값이 0 인 플래그는 없는 것과 같으므로 0 을 넣으면 지웁니다.
     * @details 조건식은 `ConditionExpr` 이다. 플래그는 팩의 플래그 표(`*.flags.xml`, `FlagRegistry`)에 선언된 것만 읽는다 — 그냥 이름(`hasKey && count>=3`)도 `flag(hasKey)` 도 같다(`makeNameResolver`).
     *          조건식은 읽을 때 컴파일하므로 값을 바꾸는 함수는 글을 받지 않는다(감시 값이 글로 묻는 읽기는 `findDeclaredFlag` 하나다). 리비전은 값이 실제로 바뀔 때마다 오른다. 조건 결과를 캐시하는 쪽이 다시 셀 때를 알 수 있다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API GameFlags
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "FLAG" };
        static constexpr const utf8*     kConditionName = "flag"; ///< 플래그 값을 읽는 조건(등록은 `GameConditions.cpp`)

        /**
         * @brief 팩의 플래그 표에 선언된 월드 플래그를 읽는 이름 표입니다. 게임 데이터의 조건식을 컴파일하는 실행기가 넘긴다. 파티 · 플레이어 플래그를 묻는 식은 컴파일 오류다.
         * @details 선언되지 않은 그냥 이름은 컴파일 오류다(명시 호출 `flag(x)` 는 칸 형식 `FlagName` 이 이름 표와 상관없이 거절한다). 오타가 플래그 0 으로 읽히지 않는다. 표가 하나라 실행기마다 선언 칸을 두지 않는다.
         */
        static ConditionNameResolver makeNameResolver();
        /** @brief 파티 · 플레이어 플래그도 읽는 `makeNameResolver` 입니다. 평가할 때 주체를 넣는 실행기(`GameConditions::fillFlags` · `PlayerConditions::fill`)만 넘긴다. */
        static ConditionNameResolver makeSubjectNameResolver();

        /** @brief 판의 플래그 표입니다(`FlagScope::World`). */
        GameFlags();
        /** @brief @p scope 의 플래그만 받는 표입니다. */
        explicit GameFlags( FlagScope scope );

        /** @brief @p scope 로 선언된 플래그가 이 표에 살 수 있으면 true 입니다. 플레이어의 표는 파티 플래그도 받는다(파티가 없는 플레이어의 몫). */
        [[nodiscard]] bool supportsScope( FlagScope scope ) const;

        // 플래그는 선언 표가 만든 `FlagName` 으로만 받는다. 글 · 해시를 받으면 선언하지 않은 이름(오타)이 아무 조건도 읽지 않는 플래그가 된다.
        // 빈 이름은 받지 않는다.

        /** @brief 값을 정합니다. 0 이면 지웁니다. 이 표가 받지 않는 범위의 플래그는 오류(`GameFlags.ScopeMismatch`)를 남기고 넣지 않습니다. */
        void setFlag( const FlagName& flag, int32 value = 1 );
        /** @brief 값을 더하고 새 값을 반환합니다(받지 않는 범위의 플래그면 0). */
        int32 addFlag( const FlagName& flag, int32 delta );
        /** @brief 값입니다. 0 은 "지움" 과 같은 뜻이라 없는 플래그는 0 입니다(값 0 을 따로 저장하지 않는다). 이 표가 받지 않는 범위의 플래그면 `setFlag` 와 같은 오류입니다. */
        int32 getFlag( const FlagName& flag ) const;
        /** @brief 이름이 @p name 인 선언된 플래그의 값입니다(세운 적 없으면 0). 선언되지 않은 이름(`*.flags.xml` 에 없음)이거나 이 표가 받지 않는 범위면 값이 없습니다. */
        optional<int32> findDeclaredFlag( string_view name ) const;
        /** @brief 0 이 아닌 값이 있으면 true 입니다. 이 표가 받지 않는 범위의 플래그면 `setFlag` 와 같은 오류입니다. */
        bool hasFlag( const FlagName& flag ) const;
        /** @brief 지웁니다. 있었으면 true 입니다. */
        bool clearFlag( const FlagName& flag );
        /** @brief 판이 끝나 판 수명(`FlagLifetime::Run`)과 그보다 짧은 플래그를 지웁니다. 판의 끝은 `WorldSubsystem::endRun` 하나다 — 월드의 상태만 남거나 플래그만 지워지지 않게 그것만 부른다. */
        void endRun( const OwnerKey<WorldSubsystem>& key );
        void clear();

        /** @brief 컴파일된 조건식을 이 플래그로 평가합니다. 빈 식은 참입니다. */
        bool evaluate( const ConditionExpr& expression ) const;
        /** @brief 이 표를 넣은 조건 문맥입니다. 자기 표를 든 실행기(키트)가 데이터의 `when` 을 이 플래그로 볼 때 씁니다. 씬의 플래그는 `GameConditions::fillFlags` 가 채웁니다. */
        [[nodiscard]] GameplayContext makeContext() const;

        /** @brief 세이브용 목록을 이름 순(대소문자 무시 사전순)으로 채웁니다. */
        void fillEntries( vector<GameFlagEntry>& outListEntry ) const;
        /**
         * @brief 플래그를 이름 순으로 씁니다. 같은 플래그면 넣은 순서와 상관없이 같은 바이트가 나옵니다.
         *        `writeState` 의 바이트로 모두 바꿉니다. 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        uint32 getRevision() const { return _revision; }
        size_t getCount() const { return _mapFlag.size(); }

    private:
        /**
         * @brief 선언한 수명(`<Flag lifetime>`)이 @p lifetime 이거나 그보다 짧은 플래그를 지우고 지운 수를 돌려줍니다 — 판이 끝나면(`Run`) 방 플래그도 지워진다.
         * @details 선언이 빠진 플래그(내린 모드의 것)는 수명을 몰라 남긴다.
         */
        FUNCTION( TestCallable )
        int32 clearLifetime( FlagLifetime lifetime );
        /** @brief 세이브에서 복원합니다. 지금 값은 모두 지웁니다. */
        FUNCTION( TestCallable )
        void restoreEntries( const vector<GameFlagEntry>& listEntry );
        /** @brief 이 표가 받지 않는 범위의 플래그면 오류(`GameFlags.ScopeMismatch`)를 남기고 true 입니다. 선언이 빠진 플래그(내린 모드의 것)는 범위를 몰라 받습니다. */
        [[nodiscard]] bool rejectForeignFlag( const FlagName& flag ) const;

    private:
        unordered_map<FlagName, int32> _mapFlag;
        uint32                         _revision;
        FlagScope                      _scope; ///< 이 표가 누구의 몫인지(세이브에 싣지 않는다 — 가진 쪽이 정한다)
    };
} // namespace sw
