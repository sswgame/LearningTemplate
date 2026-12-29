/**
 * @file MaterialChangeHistorySubsystem.h
 * @brief 머티리얼 변경 기록 — 실행 중 파라미터 · 텍스처 · 퍼뮤테이션 스위치 · 메시의 머티리얼 교체를 누가 무엇에서 무엇으로 바꿨는지 모읍니다.
 * @details 엔진 창구 `IMaterialChangeListener` 에 걸린다. DevTools 에 있어 배포 구성에는 없다. 기본은 꺼져 있다 — 켜면 세터마다 값을 글로 뜨고 호출 스택을 잡는다.
 *          켜고 끄기는 개발 명령 `material.changes`, 보기는 HUD `materialchanges` 섹션 · 에디터 렌더 디버거 창이다. 드라이버 디버거(RenderDoc)는 바뀐 값은 보여도 바꾼 코드를 모른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Rendering/Graphics/Material/IMaterialChangeListener.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MaterialChangeHistorySubsystem
     * @brief 머티리얼 변경 기록부입니다. 엔진 서비스이고 스레드 안전합니다(세터는 씬 로드 워커 · 병렬 틱에서도 불린다).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API MaterialChangeHistorySubsystem final : public Subsystem
    {
    public:
        /** @brief 변경 기록 한 줄입니다. 같은 자리에서 같은 값을 되풀이해 바꾸면(애니메이션) 한 줄에 겹쳐 셉니다. */
        struct Record
        {
            string             _ownerName; ///< 머티리얼 이름(인스턴스는 부모 이름) · 메시는 오브젝트 이름
            string             _previous;  ///< 마지막 변경의 앞 값
            string             _current;
            hashed_string      _name; ///< 파라미터 · 스위치 이름(교체는 비었다)
            CallStack          _stack{};
            const void*        _pOwner{ nullptr }; ///< 가르는 데만 쓴다 — 따라가지 않는다
            uint64             _serial{ 0 };       ///< 마지막 변경의 번호(클수록 최근)
            uint32             _count{ 0 };        ///< 이 줄에 겹친 변경 수
            MaterialChangeType _type{ MaterialChangeType::Parameter };
        };

        REFLECT_BODY( DevReflect );
        static constexpr uint32 kCapacity = 256; ///< 줄 수의 상한. 넘으면 가장 오래전에 바뀐 줄이 밀린다
        SW_SUBSYSTEM_NAME( "MaterialChangeHistorySubsystem", MemoryTag::RenderCPU );

        MaterialChangeHistorySubsystem();

        [[nodiscard]] bool isRecording() const { return _bRecording.load( std::memory_order_relaxed ) != SW_FALSE; }
        void               setRecording( bool bRecording ) { _bRecording.store( bRecording ? SW_TRUE : SW_FALSE, std::memory_order_relaxed ); }
        void               clear();
        /** @brief 기록이 바뀔 때마다 오르는 번호입니다. 같으면 다시 복사할 까닭이 없다. */
        [[nodiscard]] uint64 getSerial() const { return _serial.load( std::memory_order_acquire ); }
        /** @brief 기록을 최근 것부터 복사합니다. */
        void copyRecords( vector<Record>& outListRecord ) const;
        /**
         * @brief 바꾼 코드 한 줄(`함수 (파일:줄)`)입니다. 세터 안의 프레임은 건너뛴다. 심볼을 풀 수 없으면 빈 글입니다.
         * @details 심볼 변환은 전역 잠금을 잡고 느려 스택마다 한 번만 풀고 담아 둔다. 보는 쪽(HUD · 명령 · 에디터)만 부른다.
         */
        [[nodiscard]] string findCaller( const CallStack& stack ) const;
        /** @brief 엔진 창구로 이 기록부를 봅니다. 등록이 이것을 그 칸에 건다. */
        IMaterialChangeListener& getMaterialChangeListener() { return _materialChangeListener; }

    private:
        /** @brief 엔진 창구 구현입니다. 다중 상속 대신 멤버로 건다(`AssetLoadProfilerSubsystem` 과 같은 꼴). */
        class MaterialChangeListener final : public IMaterialChangeListener
        {
        public:
            explicit MaterialChangeListener( MaterialChangeHistorySubsystem& owner )
                : _owner{ owner }
            {
            }

            bool isRecording() const override { return _owner.isRecording(); }
            void recordMaterialChange( const MaterialChange& change ) override { _owner.record( change ); }

        private:
            MaterialChangeHistorySubsystem& _owner;
        };

        void record( const MaterialChange& change );
        /** @brief 심볼로 푼 스택 글 @p stackText 에서 머티리얼 세터 밖의 첫 프레임을 골라 줄 번호 표시를 뗀 글입니다. 없으면 빈 글입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static string_view findCallerLine( string_view stackText );

    private:
        mutable mutex                                    _mutex;
        vector<Record> _listRecord                       SW_GUARDED_BY( _mutex );
        mutable unordered_map<uint64, string> _mapCaller SW_GUARDED_BY( _mutex ); ///< 스택 해시마다 푼 호출 줄
        atomic<uint64>                                   _serial;
        atomic<uint8>                                    _bRecording;
        MaterialChangeListener                           _materialChangeListener;

        SW_SUBSYSTEM_SLOT( MaterialChangeHistorySubsystem, Optional, HostOnly );
    };
} // namespace sw
