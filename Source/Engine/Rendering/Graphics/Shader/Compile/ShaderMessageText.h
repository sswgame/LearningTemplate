/**
 * @file ShaderMessageText.h
 * @brief 셰이더 메시지(`gpu_message.hlsli`)에 적은 글입니다 — 전처리한 셰이더 글에서 글을 번호로 바꾸고, 그 번호와 인자 비트를 다시 글로 풉니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogRecord.h"

namespace sw
{
    /** @brief 셰이더 메시지를 켠 변형의 define 입니다(`gpu_message.hlsli`). `-gv_gpuMessages` 가 켜진 개발 빌드에서 모든 패스에 붙는다(`RenderPassTypeInfo::selectShader`). */
    inline constexpr const utf8* kGPUMessagesDefine = "SW_GPU_MESSAGES_ENABLED";
    /** @brief 메시지 링을 렌더 타깃 칸 뒤의 레지스터에 두는 define 입니다(`shaderslot::kGPUMessageUAVBehindTargets`). 기능 수준 11_1 이상의 D3D11 장치에서 그래픽스 단계에만 붙는다. */
    inline constexpr const utf8* kGPUMessagesBehindTargetsDefine = "SW_GPU_MESSAGES_BEHIND_TARGETS";

    /**
     * @struct ShaderMessageText
     * @brief 셰이더에 적은 메시지 글 하나입니다.
     * @details HLSL 에는 문자열 형식이 없어 글을 셰이더 안에 둘 수 없다. 메시지 매크로는 글을 `SW_GPU_TEXT_ID( 심각도, "글" )` 로 펼치고, 컴파일이 전처리와 컴파일 사이에
     *          그 자리를 번호(심각도 2 비트 + 파일 이름과 글의 해시 30 비트)로 바꾼다. 글은 셰이더 DDC 에 번호로 적어 두고 메시지를 읽는 쪽이 찾는다(`ShaderCompiler::findMessageText`).
     *          언리얼 ShaderPrint 가 셰이더의 `TEXT("…")` 를 전처리 단계에서 해시로 바꾸는 것과 같은 자리다.
     *
     *          서식은 `%f`(실수) · `%d` `%i`(부호 있는 정수) · `%u`(부호 없는 정수) · `%x`(16 진) · `%%` 이고, 자리는 인자 칸 차례다. 틀린 서식은 컴파일 오류다.
     */
    struct SW_API ShaderMessageText
    {
        uint32 _id{ 0 };
        string _source; ///< 글을 적은 셰이더 파일 이름(로그에 싣는다)
        string _format;

        /**
         * @brief 전처리한 글 @p text 의 글 표지를 모두 번호로 바꿔 @p outText 에 담고, 찾은 글을 돌려줍니다(번호마다 하나).
         * @return 서식이 틀렸거나 다른 두 글의 번호가 같으면 오류다(셰이더 컴파일이 그 글로 실패한다). 표지가 없으면 빈 목록이고 @p outText 는 @p text 그대로다.
         */
        [[nodiscard]] static expected<vector<ShaderMessageText>> resolveAll( string_view text, string& outText );
        /** @brief 번호에 든 심각도입니다. 글을 찾지 못한 번호에도 쓸 수 있다. */
        [[nodiscard]] static LogLevel getSeverity( uint32 id );

        /** @brief 인자 비트 @p pArgument(`SW_GPU_MESSAGE_ARGUMENT_COUNT` 칸)를 서식에 채워 @p pOut 에 씁니다(할당 없음, 넘치면 자른다). */
        void format( const uint32* pArgument, utf8* pOut, uint32 capacity ) const;

        /** @brief DDC 항목의 서술입니다. 번호 하나에 항목 하나다. */
        [[nodiscard]] static string makeCacheDescription( uint32 id );
        [[nodiscard]] vector<uint8> encode() const;
        /** @brief `encode` 의 역입니다. 꼴이 맞지 않으면 빈 값입니다. */
        [[nodiscard]] static optional<ShaderMessageText> decode( uint32 id, const vector<uint8>& bytes );
    };
} // namespace sw
