// compute_pass.hlsli — 파이프라인 XML 의 컴퓨트 패스(`_type="Compute"`)가 받는 값입니다. C++: `executeComputePass`(ComputePassExecutor.cpp).
// 첨부는 RW 텍스처로 묶인다 — 에뮬 백엔드(DX11 · GL)의 컴퓨트는 샘플 텍스처를 읽지 못한다. 쓰는 쪽(슬롯 0)이 출력, 그 뒤가 선언한 입력 순서다.
// GL 은 묶은 포맷과 셰이더 선언이 같아야 하므로, 이 파일을 include 하기 전에 슬롯 포맷을 적는다:
//     #define SW_RW_SLOT0_GL_FORMAT "rgba16f"
// 디스패치는 출력 크기만큼의 스레드다 — 그룹 크기는 이 셰이더의 numthreads 를 리플렉션으로 읽는다.
// 이름 바인딩(`_inputBinding="Name"`)은 이 파일 대신 셰이더가 루트 상수를 선언 차례로 적는다:
//     SW_ROOT_CONSTANTS_BEGIN { uint g_ComputeWidth; uint g_ComputeHeight; uint g_<출력>Index; [uint g_<출력>HistoryIndex;] uint g_<입력>Index ...; float g_<값> ...; }; SW_ROOT_CONSTANTS_END
// 출력은 RW 번호(Bindless::storeRwTexture2D), 기록 · 입력은 읽기 번호다(PassTexture::loadNamed · getNamedSize, 빠진 입력 · 버린 기록은 kInvalidIndex).
// 에뮬 백엔드는 기록 · 입력을 머티리얼 칸 띠에 차례로 건다 — 셰이더 머리에 MATERIAL_TEXTURE_COUNT(기록 + 입력 수)를 적는다.
#ifndef SW_COMPUTE_PASS_HLSLI
#define SW_COMPUTE_PASS_HLSLI

#include "binding/binding.hlsli"

SW_ROOT_CONSTANTS_BEGIN
{
    uint g_ComputeOutputIndex; // 출력의 RW 번호(네이티브) · RW 슬롯 서수(에뮬)
    uint g_ComputeInput0Index; // 첫 입력(없으면 kInvalidIndex)
    uint g_ComputeInput1Index; // 둘째 입력(없으면 kInvalidIndex)
    uint g_ComputeWidth;       // 출력 크기(px)
    uint g_ComputeHeight;
};
SW_ROOT_CONSTANTS_END

#endif
