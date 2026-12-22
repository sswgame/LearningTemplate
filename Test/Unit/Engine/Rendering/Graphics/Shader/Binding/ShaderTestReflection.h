/**
 * @file ShaderTestReflection.h
 * @brief 셰이더 바인딩 테스트가 손으로 리플렉션을 채우는 도우미입니다(Tests 폴더라 배포에 없다).
 * @details 배열 크기 기본값은 파일마다 다르다(레이아웃 1, 계약 검사 0). 그래서 여기서는 기본값을 두지 않고 파일의 한 줄 감싸개가 정한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

namespace sw::test
{
    struct ShaderTestReflection
    {
        /** @brief 손으로 적는 리플렉션 라벨을 종류로 바꿉니다(리플렉터가 내던 옛 글자 그대로 — 테스트 표를 읽기 쉽게 둔다). */
        static ShaderBindingKind toKind( string_view label )
        {
            if ( label == "Texture" )
                return ShaderBindingKind::Texture;
            if ( label == "Sampler" )
                return ShaderBindingKind::Sampler;
            if ( label == "ConstantBuffer" )
                return ShaderBindingKind::ConstantBuffer;
            if ( label == "StructuredBuffer" || label == "StorageBuffer" )
                return ShaderBindingKind::StructuredBuffer;
            if ( label == "UAV" || label == "RWStructuredBuffer" )
                return ShaderBindingKind::RwStructuredBuffer;
            if ( label == "RWTexture" )
                return ShaderBindingKind::RwTexture;
            return ShaderBindingKind::Unknown;
        }

        /** @brief 리소스 하나를 @p reflection 의 리소스 목록 끝에 더합니다. */
        static void addResource( ShaderReflectionData& reflection, const utf8* pName, ShaderBindingKind kind, uint32 space, uint32 bindPoint, uint32 bindCount )
        {
            ShaderReflectedBinding resource{};
            resource._name          = pName;
            resource._kind          = kind;
            resource._registerSpace = space;
            resource._bindPoint     = bindPoint;
            resource._bindCount     = bindCount;
            reflection._listResource.push_back( resource );
        }
    };
} // namespace sw::test
