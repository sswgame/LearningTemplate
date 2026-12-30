/**
 * @file RHIBackendCommandLine.h
 * @brief 백엔드와 명령줄 이름(`dx12` · `vk` · `wgpu`) 사이의 조회입니다. 자동화 인자 · 골든 꼬리 · 재현 명령만 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/System/Config/RHIBackend.h"

namespace sw
{
    /** @struct RHIBackendCommandLine @brief 쿠킹 표의 명령줄 이름(`RHIBackendInfo::_pCommandLineName`)을 양쪽으로 찾습니다. */
    struct RHIBackendCommandLine
    {
        /** @brief 백엔드의 명령줄 이름입니다. 열거 범위 밖이면 nullptr 입니다. */
        static constexpr const utf8* findName( RHIBackend backend )
        {
            const RHIBackendInfo* const pInfo = RHIBackendInfoTable::find( backend );
            return pInfo != nullptr ? pInfo->_pCommandLineName : nullptr;
        }

        /** @brief 명령줄 이름이 @p name 인 항목입니다. 별칭 · 대소문자 무시는 두지 않는다(`-vk` 와 같은 철자 하나). 없으면 nullptr 입니다. */
        static constexpr const RHIBackendInfo* findInfo( string_view name )
        {
            for ( const RHIBackendInfo& info : RHIBackendInfoTable::kArrInfo )
            {
                if ( name == info._pCommandLineName )
                    return &info;
            }
            return nullptr;
        }
    };
} // namespace sw
