/**
 * @file RenderBufferEntry.h
 * @brief 그래프 밖 버퍼 목록 · CPU 읽기 결과의 값 형식입니다. 우편함 서비스(`RenderDebugRegistrySubsystem`) 없이 값만 보는 곳(에디터 창의 ViewState)이 이 헤더를 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    enum class ShaderScalarType : uint8;

    /** @brief 그래프 밖 버퍼 하나입니다(`RenderGraphImportedResourceTable` 등록 — 늘 크기가 있다). */
    struct RenderBufferEntry
    {
        /** @brief 원소 안의 멤버 하나입니다(그 버퍼를 거는 컴퓨트 셰이더의 리플렉션). */
        struct Member
        {
            string           _name;
            ShaderScalarType _scalar{}; ///< 성분의 수 종류(`ShaderVariableInfo::_scalar`, 0 이 `Unknown`)
            uint32           _offset{ 0 };
            uint32           _sizeBytes{ 0 };
        };

        string         _name;
        uint32         _slot{ 0 };         ///< 뷰 칸(주 시점 0)
        uint32         _elementSize{ 0 };  ///< 원소 바이트(표는 크기 있는 등록만 받는다)
        uint32         _elementCount{ 0 }; ///< 원소 수
        vector<Member> _listMember;        ///< 원소 배치 — 컴퓨트가 이 버퍼를 건 것을 본 뒤에 찬다(원소 크기가 셰이더 선언과 다르면 비운다)
    };

    /** @brief 버퍼 하나를 CPU 로 읽은 결과입니다. */
    struct RenderBufferContent
    {
        RenderBufferEntry _entry{};
        vector<uint8>     _bytes{};
        uint32            _serial{ 0 }; ///< 요청 번호(`requestBufferRead` 가 돌려준 값)
    };
} // namespace sw
