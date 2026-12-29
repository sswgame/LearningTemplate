/**
 * @file ShaderBindingLayout.h
 * @brief 여러 스테이지의 ShaderReflectionData 를 합쳐 이름과 레지스터로 조회할 수 있는 바인딩 레이아웃을 만듭니다.
 * @details "셰이더만 고치면 된다"를 떠받치는 핵심입니다. C++ 미러 struct 없이 런타임 리플렉션만 믿습니다.
 */
#pragma once
#include "Core/Container/IdentityToken.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /// @brief 합쳐진 바인딩 슬롯 하나입니다(이름, 레지스터, CB 멤버). 백엔드는 모든 단계에 같은 레이아웃을 걸어 단계 가시성을 들지 않는다.
    struct ShaderBindingSlot
    {
        hashed_string              _name;
        ShaderBindingType          _type{ ShaderBindingType::Unknown };
        uint32                     _space{ 0 };
        uint32                     _registerIndex{ 0 };
        uint32                     _arrayCount{ 1 };
        vector<ShaderVariableInfo> _listCbMember; ///< type==ConstantBuffer 일 때만 채웁니다
        uint32                     _cbTotalSize{ 0 };
        /**
         * @brief StructuredBuffer<T> 원소 하나의 바이트 수입니다(type==StructuredBuffer/RwStructuredBuffer 일 때만, 모르면 0).
         * @details 셰이더가 선언한 stride 입니다. 이 슬롯에 설정하는 버퍼는 같은 stride 로 만들어야 합니다. DX11 은 SRV 의 구조
         *          stride 가 셰이더 선언과 다르면 디버그 레이어가 드로우마다 오류를 내고(값도 보장되지 않습니다), DX12 는
         *          디스크립터 테이블의 StructuredBuffer SRV 가 같은 제약을 갖습니다. 원래 값은 백엔드마다 다를 수 있습니다
         *          (DX 자연 패킹 / SPIR-V std430). 지금은 SPIR-V 도 `-fvk-use-dx-layout` 으로 DX 규칙을 따르지만,
         *          레이아웃은 여전히 디바이스 백엔드로 빌드한 것을 씁니다.
         */
        uint32 _elementStride{ 0 };
        /// @brief StructuredBuffer<T> 원소의 멤버(이름, 타입, 오프셋)입니다. `_elementStride` 와 같이 채웁니다.
        vector<ShaderVariableInfo> _listElementMember;
    };

    /**
     * @struct ShaderEngineCbMember
     * @brief 엔진 CB 멤버 하나를 채우는 데 필요한 정보입니다. 드로우 전에 미리 계산해 둡니다.
     * @details 멤버 이름의 `hashed_string`(전역 intern 테이블 조회)과 bindless 번호 칸 대조(`shaderslot::BindlessIndexField::tryParse`)는
     *          레이아웃에만 달린 값이라 드로우마다 하지 않고 PSO 마다 한 번 계산합니다.
     */
    struct ShaderEngineCbMember
    {
        hashed_string                    _valueKey;         ///< EngineConstantValues 조회 키(= 멤버 이름)
        optional<EngineTextureRole>      _autoIndexTexture; ///< 번호 칸이 엔진 텍스처의 것이면 그 역할이다(값이 없을 때 레지스트리에서 역할로 찾는다)
        optional<EngineStructuredBuffer> _autoIndexBuffer;  ///< 번호 칸이 엔진 구조 버퍼의 것이면 그 열거자다(레지스트리를 열거자로 찾는다). 둘 다 없으면 번호 칸이 아니다
        uint32                           _offset{ 0 };
        uint32                           _size{ 0 };

        /** @brief 값이 없을 때 바인더가 레지스트리에서 번호를 채우는 칸이면 true 입니다. */
        bool isAutoIndex() const { return _autoIndexTexture.has_value() || _autoIndexBuffer.has_value(); }
    };

    /**
     * @struct ShaderEngineCbPlan
     * @brief 엔진 상수 버퍼 하나(PassCB · ViewCB · FrameCB)를 채우는 계획입니다. 셰이더가 그 버퍼를 읽지 않으면 비어 있습니다.
     */
    struct ShaderEngineCbPlan
    {
        vector<ShaderEngineCbMember> _listMember;
        uint32                       _size{ 0 };                    ///< 버퍼 바이트(선언 크기와 멤버 끝 중 큰 쪽)
        uint64                       _layoutHash{ 0 };              ///< 멤버 키 · 오프셋 · 크기의 해시. 같으면 같은 값에서 같은 바이트가 나온다
        bool                         _bReadsMaterialIndex{ false }; ///< 머티리얼 버퍼의 번호 칸이 있다(`FrameResourceRegistry::getNonMaterialVersion`)
        bool                         _bHasIndexField{ false };      ///< bindless 번호 칸이 하나라도 있다 — 바이트가 값뿐 아니라 패스의 레지스트리에도 달렸다(뷰 · 프레임 버퍼에는 없다)

        bool isEmpty() const { return _size == 0; }
    };

    /**
     * @struct ShaderResourceBindOp
     * @brief 셰이더가 선언한 엔진 구조 버퍼(`shaderslot::kArrEngineStructuredBufferName`) 슬롯 하나를 프레임 레지스트리의 버퍼로 거는 정보입니다. 레이아웃을 만들 때 계산해 둡니다.
     * @details 레지스트리에 버퍼를 등록하는 쪽은 엔진 구조 버퍼뿐이라 그 밖의 선언(컴퓨트 매개변수 · 패스 전용 버퍼 · 텍스처)은 여기 들지 않는다.
     */
    struct ShaderResourceBindOp
    {
        hashed_string          _lookupKey; ///< 진단 이름(셰이더 선언 이름 그대로, `shaderslot::kArrEngineStructuredBufferName`)
        EngineStructuredBuffer _buffer{};  ///< 레지스트리에서 찾을 엔진 구조 버퍼
        uint32                 _registerIndex{ 0 };
        uint32                 _elementStride{ 0 }; ///< 셰이더 원소 크기(`ShaderBindingSlot::_elementStride`, 모르면 0)
    };

    /**
     * @class ShaderBindingLayout
     * @brief PSO 하나(VS+PS 혹은 CS)의 합쳐진 바인딩 레이아웃입니다. 이름과 레지스터로 조회합니다.
     */
    class SW_API ShaderBindingLayout
    {
    public:
        /** @brief 스테이지별 리플렉션 데이터를 합쳐 레이아웃을 만듭니다. */
        static ShaderBindingLayout make( const vector<pair<ShaderStage, const ShaderReflectionData*>>& listStageReflection );

        /** @brief 셰이더 선언 이름으로 슬롯을 찾습니다(없으면 nullptr). */
        const ShaderBindingSlot* find( const hashed_string& name ) const;
        /** @brief 엔진 구조 버퍼 @p buffer 의 선언 슬롯입니다. 셰이더가 선언하지 않았으면 nullptr 입니다. */
        const ShaderBindingSlot* find( EngineStructuredBuffer buffer ) const;

        /** @brief 전체 슬롯 목록입니다. */
        const vector<ShaderBindingSlot>& getSlots() const { return _listSlot; }
        /** @brief 슬롯이 하나도 없으면 true 입니다(컴파일이나 리플렉션 실패 등). */
        bool isEmpty() const { return _listSlot.empty(); }
        /**
         * @brief 이 레이아웃 한 벌의 정체성입니다. 레이아웃을 키로 쓰는 표는 주소 대신 이것을 든다.
         * @details 핫 리로드가 지운 레이아웃 자리(캐시 항목)에 다시 지은 레이아웃은 주소가 같아도 정체성이 다르다. 그래서 옛 레이아웃으로 만든 값을 집지 않는다.
         */
        const IdentityToken& getIdentity() const { return _identity; }

        // ------------------------------------------------------------------------------
        // 드로우 경로용 사전 계산: computeBindPlan() 이 한 번만 채웁니다
        // ------------------------------------------------------------------------------
        /**
         * @brief 엔진 상수 버퍼 @p buffer 를 채우는 계획입니다(멤버 · 크기 · 배치 해시). 칸이 어느 버퍼에 드는지는 셰이더의 cbuffer 이름(선언 자리)이 정한다.
         * @details 배치 해시가 같으면 같은 값에서 같은 바이트가 나온다 — 한 패스에서 PSO 가 바뀌어도 슬롯을 다시 쓸지, 뷰 · 프레임 버퍼를 나눠 쓸지 가른다.
         *          엔진 버퍼가 아닌 cbuffer(컴퓨트 매개변수 · 루트 상수 에뮬)는 어느 계획에도 들지 않는다.
         */
        const ShaderEngineCbPlan& getEngineCbPlan( EngineConstantBuffer buffer ) const { return _arrEngineCbPlan[buffer]; }
        /** @brief 머티리얼 CB 슬롯을 거는 셰이더인지입니다. 거는 셰이더에서만 머티리얼 CB 가 멀티 드로우 병합 키다. */
        bool usesMaterialCb() const { return _bUsesMaterialCb == SW_TRUE; }
        /**
         * @brief 머티리얼 데이터(구조 버퍼 · CB)나 텍스처를 읽는 셰이더인지입니다.
         * @details 읽지 않는 셰이더(깊이 · 그림자의 불투명 변형)는 머티리얼이 달라도 같은 그리기다 — 멀티 드로우가 머티리얼을 병합 키에서 뺀다
         *          (언리얼이 깊이 패스에서 불투명 머티리얼을 기본 머티리얼로 바꿔 커맨드를 합치는 자리).
         */
        bool usesMaterialData() const { return _bUsesMaterialData == SW_TRUE; }
        /**
         * @brief @p packed 의 선언대로 싼 머티리얼 데이터(구조 버퍼 원소 · 머티리얼 CB)를 이 레이아웃의 셰이더가 읽어도 값이 맞는지입니다.
         * @details 이 셰이더가 읽지 않는 버퍼는 견주지 않는다. 읽는 버퍼는 @p packed 에도 있고 크기와 멤버(이름 · 오프셋 · 크기 · 형식)가 같아야 한다.
         *          핫 리로드가 머티리얼을 새 구조로 다시 싼 뒤에 옛 PSO 로 되돌려도 되는지 가른다(`RenderPSOCache::restore*PSO`).
         */
        [[nodiscard]] bool canReadMaterialDataPackedFor( const ShaderBindingLayout& packed ) const;
        /** @brief 엔진 구조 버퍼 슬롯의 바인딩 목록입니다. */
        const vector<ShaderResourceBindOp>& getResourceBindOps() const { return _listResourceBindOp; }

    private:
        void rebuildIndex();
        /** @brief 드로우마다 반복하던 계산을 여기서 한 번만 합니다(make 끝에서 부릅니다). */
        void computeBindPlan();

    private:
        vector<ShaderBindingSlot>            _listSlot;
        unordered_map<hashed_string, uint32> _mapNameToSlot;
        /// @brief 엔진 구조 버퍼마다 `_listSlot` 번호 + 1 입니다. 0 이 "선언 없음" 이라 기본 생성한 레이아웃도 값 초기화만으로 비어 있다. `rebuildIndex` 가 채운다.
        EnumArray<EngineStructuredBuffer, uint32> _arrEngineBufferSlotPlusOne{};

        EnumArray<EngineConstantBuffer, ShaderEngineCbPlan> _arrEngineCbPlan;
        uint8                                               _bUsesMaterialCb{ SW_FALSE };
        uint8                                               _bUsesMaterialData{ SW_FALSE };
        vector<ShaderResourceBindOp>                        _listResourceBindOp;
        IdentityToken                                       _identity{ IdentityToken::make() }; ///< 만들 때 한 번 받는다(사본은 같은 내용이라 나눠 든다)
    };
} // namespace sw
