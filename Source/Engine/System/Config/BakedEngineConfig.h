/**
 * @file BakedEngineConfig.h
 * @brief 구성 때 구운 `EngineConfig.json` 사본의 섹션 하나를 설정 표(`ConfigSubsystem`)보다 먼저 읽는 창구입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ScopedStartupTypeRegistry.h"

namespace sw
{
    /**
     * @struct BakedEngineConfig
     * @brief 기동 중 설정 표가 서기 전에 필요한 엔진 설정 섹션을 읽습니다(전부 static).
     */
    struct SW_API BakedEngineConfig
    {
        /**
         * @brief 이 플랫폼의 덮어쓰기를 덮은 사본(`PlatformConfigOverride`)에서 `EngineConfig` 의 구조체 칸 @p pSection 을 @p T 로 읽습니다.
         * @details 엔진 설정 전체가 아니라 그 섹션만 읽는다 — 전체에는 타입 표에 올라야 읽는 칸이 있고, 다른 칸의 오류는 뒤에 서는 설정 표가 알린다.
         *          @p T 는 내장 형식 칸만 든 구조체다(`ScopedStartupTypeRegistry`).
         */
        template <typename T>
        [[nodiscard]] static expected<T> readSection( const utf8* pSection )
        {
            const expected<string> text = readSectionText( pSection );
            if ( text.has_value() == false )
                return unexpected( text.error() );
            const ScopedStartupTypeRegistry startupTypeRegistry{ ReflectTypeName::typeFullyQualifiedName<T>() };
            return ConfigSubsystem::parseConfig<T>( *text, pSection );
        }

    private:
        [[nodiscard]] static expected<string> readSectionText( const utf8* pSection );
    };
} // namespace sw
