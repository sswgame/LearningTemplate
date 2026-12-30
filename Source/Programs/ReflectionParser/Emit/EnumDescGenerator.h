/**
 * @file EnumDescGenerator.h
 * @brief 열거형 서술자(`EnumInfoDesc`) · 열거자 값 표 · 비트 연산자 트레이트(`FlagOps.gen.h`)의 생성기입니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    struct ParsedEnumInfo;
    struct ParsedHeader;

    /** @brief ENUM 하나의 등록 코드를 냅니다. 받은 글은 부르는 쪽(`CodeGenerator`)이 갖고 있습니다. */
    class EnumDescGenerator
    {
    public:
        /** @param outputFilePath 등록 코드가 놓일 파일입니다. 열거자 값의 `#line` 뒤에 줄 번호를 이 파일로 되돌립니다. */
        EnumDescGenerator( string_view sourceFilePath, string_view outputFilePath, string_view moduleName );

        /** @brief 비트 연산자 트레이트를 켤 `ENUM(Flags)` 를 `<기반 타입>\t<정규 이름>` 줄로 모읍니다. 밖에서 다시 선언할 수 없는 열거형(클래스 안 · 이름 없는 이름공간)은 알리고 뺍니다. */
        static vector<string> collectFlagEnums( const ParsedHeader& header );
        /** @brief `collectFlagEnums` 의 줄 하나를 전방 선언과 `sw::EnumUtil::IsBitFlagEnum` 특수화로 냅니다(`FlagOps.gen.h` 우산). */
        static void emitFlagTrait( CodeEmit& emit, string_view flagEnum );

        /** @brief 열거형 서술자(`EnumInfoDesc`)와 등록자를 출력합니다. */
        void emitEnumAutoRegister( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const;

    private:
        /**
         * @brief 열거자 값(`ENUMERATOR( Data = … )`)의 표 `kArrData` 를 출력합니다. 적지 않은 열거형이면 아무것도 쓰지 않습니다. @p outBuffer 는 파일 처음부터 모은 글이어야 합니다(줄 번호를 센다).
         * @details 값마다 상수 하나로 내고 그 앞에 열거자 줄의 `#line` 을 둔다. 표의 줄로 바로 적으면 틀린 값의 오류가 표를 부르는 줄에 난다.
         */
        void emitEnumDataTable( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const;

    private:
        string_view _sourceFilePath;
        string_view _outputFilePath;
        string_view _moduleName;
    };
} // namespace sw
