/**
 * @file DebugStatHistory.h
 * @brief 디버그 HUD 섹션 하나의 줄 값을 갱신마다 담는 기록입니다. Debug Stats 창의 줄 그래프와 시간순 CSV 가 읽습니다.
 * @details Godot Debugger 의 Monitors(값을 누르면 시간 그래프), 언리얼 CSV 프로파일러(`csvprofile` 의 프레임마다 한 줄)에서 빌렸습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DebugHUDSectionWriter;

    struct CSVTable;

    /** @class DebugStatHistory @brief 파일 머리말 참고. 게임 스레드에서 씁니다. */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API DebugStatHistory
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 담는 표본 수입니다(4 Hz 로 60 초). 넘으면 가장 오래된 것을 버립니다. */
        static constexpr uint32 kMaxSamples = 240;

        /** @brief 기록을 비웁니다(섹션을 바꿀 때). */
        void clear();
        /** @brief @p writer 의 줄 가운데 값 첫 낱말이 수인 것을 표본 하나로 담습니다. 이번에 없는 줄은 그 표본이 빕니다. */
        void record( const DebugHUDSectionWriter& writer );
        /**
         * @brief 줄 @p label 의 값을 오래된 것부터 @p outListValue 에 담습니다. 값이 없던 표본은 건너뜁니다.
         * @return 그 줄의 값이 하나라도 있으면 true 입니다.
         */
        bool collectSeries( string_view label, vector<float32>& outListValue ) const;
        /** @brief 표본마다 한 줄, 줄 이름마다 한 칸인 CSV 표입니다(첫 칸은 표본 번호, 없던 값은 빈 칸). */
        CSVTable makeTable() const;

    private:
        struct Series
        {
            string                    _label{};
            vector<optional<float32>> _listValue{}; ///< 표본 번호 차례. 길이는 늘 `_sampleCount`
        };

        vector<Series> _listSeries{};
        PROPERTY( NoSave )
        uint32 _sampleCount{ 0 };
    };
} // namespace sw
