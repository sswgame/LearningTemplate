/**
 * @file EngineConstantValues.h
 * @brief 엔진 상수(FrameCB · ViewCB · PassCB)를 이름으로 보관하는 값 저장소입니다.
 * @details FrameRenderer 가 프레임과 패스 시드를 채우고 ShaderParameterBinder 가 리플렉션 오프셋으로
 *          꺼내 씁니다. 두 쪽이 함께 쓰는 값 타입이라 어느 한쪽 헤더에 두면 반대쪽이 쓰지도 않는
 *          헤더를 통째로 포함하게 됩니다(FrameRenderer.h 가 이 타입 하나 때문에 ShaderParameterBinder.h 를 끌어옵니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @class EngineConstantValues
     * @brief 이름 기반 값 저장소입니다(float4x4/float4/float/uint). 대형 미러 struct 를 대신합니다.
     * @details 조회는 이름 번호의 표라 값의 수와 무관하다 — 상수 버퍼를 올릴 때 셰이더 멤버마다, 패스를 시작할 때 값마다 부르므로 차례로 찾으면 상수 수의 제곱으로 는다
     *          (유니티 프로퍼티 시트의 이름 id → 칸 표 자리).
     */
    class SW_API EngineConstantValues
    {
    public:
        static constexpr uint32 kMaxValueBytes = 64; ///< float4x4 하나 크기

        /** @brief 모든 값을 비웁니다. */
        void clear()
        {
            _listEntry.clear();
            _listIndex.clear();
            ++_version;
        }

        /**
         * @brief 내용이 바뀔 때마다 증가하는 번호입니다.
         * @details 드로우마다 엔진 상수 버퍼를 새로 만들어 업로드할 필요가 있는지 판단하는 데 씁니다. 값이 그대로면
         *          같은 버퍼를 그대로 두면 됩니다. 배치마다 바뀌는 값은 루트 상수로 나가므로(binding.hlsli "드로우별 루트 상수" 절)
         *          한 패스 안에서는 보통 이 번호가 움직이지 않습니다.
         */
        uint32 getVersion() const { return _version; }

        /** @brief float4x4 값을 이름으로 설정합니다(upsert). */
        void setMatrix( hashed_string name, const float4x4& value );
        /** @brief float4 값을 이름으로 설정합니다. */
        void setFloat4( hashed_string name, const float4& value );
        /** @brief float32 값을 이름으로 설정합니다. */
        void setFloat( hashed_string name, float32 value );
        /** @brief uint 값을 이름으로 설정합니다. */
        void setUint( hashed_string name, uint32 value );
        /** @brief 원시 바이트 값을 이름으로 설정합니다. */
        void setBytes( hashed_string name, const void* pData, uint32 byteSize );

        /** @brief 이름으로 값을 찾습니다(없으면 nullptr). */
        const uint8* find( hashed_string name, uint32& outSize ) const;

        /** @brief 이름의 값을 지웁니다(없으면 아무것도 하지 않습니다). 지우면 셰이더는 그 칸을 0 으로 읽습니다. */
        void remove( hashed_string name );

    private:
        struct Entry
        {
            hashed_string                _name;
            uint32                       _size{ 0 };
            array<uint8, kMaxValueBytes> _data{};
        };

        /** @brief @p name 의 항목 번호입니다(없으면 `constant::invalid_index::kUint32`). */
        uint32 findIndex( const hashed_string& name ) const;
        /** @brief 표에 항목 하나를 넣습니다. 표가 절반 넘게 차면 먼저 두 배로 늘린다. */
        void insertIndex( uint32 entryIndex );
        /** @brief 표를 @p capacity 칸(2 의 거듭제곱)으로 다시 짓습니다. */
        void rebuildIndex( size_t capacity );

    private:
        vector<Entry>  _listEntry;
        vector<uint32> _listIndex; ///< 열린 주소 표: 이름 번호(`hashed_string::getIndex`) → 항목 번호 + 1(0 = 빈 칸). 항목 번호와 같은 폭이라 값이 많아도 감기지 않는다
        uint32         _version{ 0 };
    };
} // namespace sw
