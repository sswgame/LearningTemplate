/**
 * @file DebugHUDSectionLines.h
 * @brief 디버그 HUD 섹션 하나의 줄을 모두 적는 곳입니다 — 줄 본문과 그 섹션의 감시 값 묶음. 게임 HUD · 에디터 씬 뷰 HUD · `hud.print` 가 함께 씁니다.
 * @details 감시 값 층(`Dev/Engine/Diagnostics/Automation`)이 HUD 레지스트리(`Dev/Engine/System/Console`)보다 위라 둘을 잇는 곳이 여기다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DebugHUDRegistrySubsystem;
    class DebugHUDSectionWriter;
    class GameObject;
    class GameObjectManager;

    struct CSVTable;
    struct DebugHUDBudgetPolicy;
    struct DebugHUDSectionRegistration;

    /** @brief 줄을 무엇으로 정렬할지입니다(`None` 은 섹션이 적은 차례). */
    ENUM()
    enum class DebugHUDRowSort : uint8
    {
        None,
        Label,
        Value,
    };

    /** @struct DebugHUDSectionLines @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API DebugHUDSectionLines
    {
        REFLECT_BODY( DevReflect );
        /** @brief 개발 창 · `hud.sort` 가 거르고 정렬하는 줄 하나입니다. */
        struct Row
        {
            string           _label{};
            string           _value{};
            GameObjectHandle _object{};
            uint32           _sourceIndex{ 0 }; ///< 섹션이 적은 차례
            uint8            _bWarning{ SW_FALSE };
        };

        /** @brief @p section 의 줄 본문을 부르고 감시 값 묶음을 뒤에 적습니다(@p writer 는 부르는 쪽이 비운다). 게임 스레드에서 부릅니다. */
        static void write( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer );
        /** @brief @p object 의 컴포넌트가 적은 감시 값을 줄로 적습니다(값이 없으면 `-`). 대상 섹션 · 대상 위 글이 함께 씁니다. */
        static void writeObjectWatches( const GameObjectManager& manager, const GameObject& object, DebugHUDSectionWriter& writer );
        /** @brief 줄 이름에 @p filter 가 들어 있으면(대소문자 무시, 빈 거르기는 모두) true 입니다. */
        static bool matchesFilter( string_view label, string_view filter );
        /** @brief @p writer 의 줄을 CSV 표(Section · Line · Value · Warning)로 바꿉니다. */
        static CSVTable makeTable( string_view sectionName, const DebugHUDSectionWriter& writer, string_view filter );
        /**
         * @brief @p table 을 `DebugStats/@p fileName` 에 쓰고 로그(`DebugStats.CSVWritten`)를 남깁니다. `hud.csv` 와 Debug Stats 창이 씁니다.
         * @return 쓴 경로. 파일 이름이 `isPlainFileName` 이 아니거나 쓰지 못하면 이유입니다.
         */
        [[nodiscard]] static expected<string> writeCSVFile( string_view sectionName, const CSVTable& table, string_view fileName );
        /**
         * @brief @p writer 의 줄에서 @p filter 에 맞는 것을 @p sort · @p order 로 늘어놓습니다.
         * @details 값 정렬은 값 첫 낱말의 수로 견준다. 수가 아닌 값은 방향과 상관없이 뒤에 섹션 차례로 둔다.
         */
        static vector<Row> makeRows( const DebugHUDSectionWriter& writer, string_view filter, DebugHUDRowSort sort, SortOrder order );
        /** @brief 줄 이름이 @p label(대소문자 무시)이고 오브젝트를 가리키는 첫 줄의 핸들입니다(없으면 무효). */
        static GameObjectHandle findLineObject( const DebugHUDSectionWriter& writer, string_view label );
        /** @brief `DevConfig.json:_debugHUDBudget` 를 읽어 예산을 새로 겁니다. 읽지 못하면 오류를 남기고 false 입니다(예산은 그대로). */
        static bool applyDataBudgets( DebugHUDRegistrySubsystem& registry );

    private:
        static void writeWatches( const DebugHUDSectionRegistration& section, DebugHUDSectionWriter& writer );
        /** @brief 폴더 구분자 · 드라이브 · 앞 점이 없는 파일 이름이면 true 입니다(`hud.csv` 가 `DebugStats/` 밖에 쓰지 않게). */
        FUNCTION( TestCallable )
        static bool isPlainFileName( string_view fileName );
        /** @brief @p policy 의 예산을 @p registry 에 겁니다(있던 것은 덮는다). */
        FUNCTION( TestCallable )
        static void applyBudgets( DebugHUDRegistrySubsystem& registry, const DebugHUDBudgetPolicy& policy );
    };
} // namespace sw
