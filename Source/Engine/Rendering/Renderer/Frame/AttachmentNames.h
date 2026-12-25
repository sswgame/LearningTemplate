/**
 * @file AttachmentNames.h
 * @brief 첨부 이름과 엔진 상수 · 자원 이름의 hashed_string 캐시입니다(프레임 렌더러의 번역 단위들이 함께 쓴다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/array.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /**
     * @struct AttachmentNames
     * @brief 어태치먼트와 패스 리소스 이름의 hashed_string 캐시입니다.
     * @details EngineConstantNames 와 같은 이유로 둔다. hashed_string 생성은 전역 레지스트리 intern
     *          (FNV 해시, 32-way 샤드 뮤텍스, 조회)이다. 이 이름들은 모두 코드 리터럴이라
     *          값이 고정이므로 한 번만 intern 한다. 특히 `bindEngineTextures` 는 DX11 과 GL 경로에서
     *          드로우 호출마다 불리므로 이름을 그 자리에서 만들면 안 된다.
     * @note 문자열이 필요한 곳에는 `view()` 를 씁니다. 락 없는 O(1) 포인터 역참조입니다.
     */
    struct AttachmentNames
    {
        /// 첨부 이름 리터럴입니다(파이프라인 XML 의 첨부 `_name`). 장면 깊이 · G버퍼 알베도는 이름과 역할이 같은지 로드가 본다(`validateEngineNamedAttachment`).
        /// 역할이 셰이더 칸을 정하는 첨부(그림자 맵 · G버퍼 노멀 …)는 여기 두지 않고 `EngineTextureRole` 로 받는다(`FrameResourceRegistry::getTexture`).
        static constexpr const utf8* kSwapchain     = "Swapchain";
        static constexpr const utf8* kSceneDepth    = "SceneDepth";
        static constexpr const utf8* kGBufferAlbedo = "GBufferAlbedo";

        /**
         * @brief 프로세스 전역 AttachmentNames 를 반환합니다.
         * @details 함수 지역 static 이라 문자열 레지스트리보다 먼저 초기화될 위험이 없다.
         */
        static const AttachmentNames& getBuiltin()
        {
            static const AttachmentNames s_names{};
            return s_names;
        }

        hashed_string _swapchain{ AttachmentNames::kSwapchain };
        hashed_string _sceneDepth{ AttachmentNames::kSceneDepth };
        hashed_string _gbufferAlbedo{ AttachmentNames::kGBufferAlbedo };
    };

    /**
     * @brief 엔진 상수 버퍼(FrameCB · ViewCB · PassCB) 필드 · 패스 자원 이름의 hashed_string 캐시입니다.
     * @details hashed_string 생성은 전역 문자열 레지스트리에 intern 하는 작업이다(FNV 해시, 샤드 공유락, 조회). 리터럴은 값이 고정이므로
     *          (패스마다 쓰는 것도) 한 번만 만들어 다시 쓴다. 상수 필드는 `shaderslot::kEngineConstants` 를 한 번 intern 한 표에서
     *          열거자로만 꺼낸다(필드마다 멤버를 두면 셰이더 표와 어긋날 수 있다).
     */
    struct EngineConstantNames
    {
        /**
         * @brief 프로세스 전역 EngineConstantNames 를 반환합니다.
         * @details 함수 지역 static 이라 첫 호출 때 한 번만, 스레드 안전하게 만들어진다. 전역 정적
         *          객체로 두면 문자열 레지스트리보다 먼저 초기화될 수 있다.
         */
        static const EngineConstantNames& getBuiltin()
        {
            static const EngineConstantNames s_names{};
            return s_names;
        }

        EnumArray<EngineConstant, hashed_string> _arrConstant{ makeConstantNames() };

        /** @brief PassCB 필드의 셰이더 이름입니다. */
        const hashed_string& get( EngineConstant constant ) const { return _arrConstant[constant]; }
        /** @brief 번호가 붙은 필드 묶음(캐스케이드 · 그레이딩)에서 @p first 부터 @p offset 번째 필드의 이름입니다. 묶음 크기는 부르는 쪽이 `EngineConstantInfo::getRunLength` 로 맞춘다. */
        const hashed_string& get( EngineConstant first, uint32 offset ) const
        {
            const uint32 index = static_cast<uint32>( first ) + offset;
            SW_ASSERT( index < kEnumCount<EngineConstant> );
            return _arrConstant[static_cast<EngineConstant>( index )];
        }
        /**
         * @brief 이름 @p name 의 열거자입니다. 엔진 상수 칸이 아니면(패스 값 · 확장 상수) 없음입니다.
         * @details 값 저장소가 항목을 넣을 때마다 묻는다(`EngineConstantValues::findBuffer` — 패스 문맥은 프레임마다 패스 전용 칸을 다시 넣는다).
         *          이름을 차례로 견주지 않게 이름 번호의 열린 주소 표에서 찾는다.
         */
        optional<EngineConstant> find( const hashed_string& name ) const
        {
            for ( size_t slot = name.getIndex() & ( kSlotCount - 1u ); _arrSlot[slot] != 0; slot = ( slot + 1u ) & ( kSlotCount - 1u ) )
            {
                const EngineConstant constant = static_cast<EngineConstant>( _arrSlot[slot] - 1u );
                if ( _arrConstant[constant] == name )
                    return constant;
            }
            return nullopt;
        }

    private:
        /// @brief 이름 번호 → 열거자 표의 칸 수입니다(2 의 거듭제곱이고 열거자 수의 두 배 이상이라 절반 아래로 찬다).
        static constexpr size_t kSlotCount = 512;
        static_assert( kEnumCount<EngineConstant> * 2u <= kSlotCount && ( kSlotCount & ( kSlotCount - 1u ) ) == 0, "엔진 상수 이름 표는 2 의 거듭제곱 칸이고 열거자 수의 두 배 이상이어야 한다" );

        static EnumArray<EngineConstant, hashed_string> makeConstantNames()
        {
            EnumArray<EngineConstant, hashed_string> arrName{};
            for ( const EngineConstant constant : EnumRange<EngineConstant>{} )
            {
                arrName[constant] = hashed_string( shaderslot::kEngineConstants[constant]._pName );
            }
            return arrName;
        }
        /** @brief 이름 번호(`hashed_string::getIndex`) → 열거자 + 1 의 열린 주소 표를 짓습니다(0 = 빈 칸). */
        static array<uint16, kSlotCount> makeSlots( const EnumArray<EngineConstant, hashed_string>& arrConstant )
        {
            array<uint16, kSlotCount> arrSlot{};
            for ( const EngineConstant constant : EnumRange<EngineConstant>{} )
            {
                size_t slot = arrConstant[constant].getIndex() & ( kSlotCount - 1u );
                while ( arrSlot[slot] != 0 )
                {
                    slot = ( slot + 1u ) & ( kSlotCount - 1u );
                }
                arrSlot[slot] = static_cast<uint16>( static_cast<uint32>( constant ) + 1u );
            }
            return arrSlot;
        }

    private:
        array<uint16, kSlotCount> _arrSlot{ makeSlots( _arrConstant ) }; ///< `find` 의 표 — `_arrConstant` 뒤에 선언해 그 뒤에 짓는다
    };
} // namespace sw
