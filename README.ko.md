**한국어** | [English](README.md) — **Proven C library v0.154.1** — [Pages](https://rubidus-api.github.io/proven_c_lib/) — [ZIP](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.154.1/proven_c_lib-v0.154.1.zip) · [HTML(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.154.1/proven_c_lib-manual-v0.154.1-en-html.zip) · [HTML(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.154.1/proven_c_lib-manual-v0.154.1-ko-html.zip) · [PDF(en)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.154.1/proven_c_lib-manual-v0.154.1-en.pdf) · [PDF(ko)](https://github.com/rubidus-api/proven_c_lib/releases/download/v0.154.1/proven_c_lib-manual-v0.154.1-ko.pdf)

# Proven C library

<img src="docs/assets/icon.svg" alt="Proven C library icon" width="128" height="128" align="right"> **[매뉴얼 웹으로 읽기](https://rubidus-api.github.io/proven_c_lib/ko/manual/)** · [9단계 튜토리얼](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-t-tutorial.html) · [처음 읽기 (0장)](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-00-start-here.html) · [English](README.md)

C의 첫 표준은 1989년에 나왔고, 그 골자가 된 K&R(*The C Programming Language*, 1978년)은 그보다도 오래되었습니다. 그사이 하드웨어와 컴퓨터 구조, 소프트웨어의 규모와 복잡도는 크게 바뀌었지만, 표준 라이브러리의 핵심 인터페이스는 거의 그대로입니다.

오래된 것이 반드시 나쁜 것은 아닙니다. 하지만 어디서 얼마나 할당하는지 호출자가 정할 수 없는 숨은 힙 할당과, 길이를 모르는 널 종료 문자열은 지금의 환경과 맞지 않습니다. 이 둘은 수많은 보안 버그와 메모리 오류의 뿌리였고, AI가 이런 코드에서 배우고 이런 코드를 대량으로 만들어 내는 지금은 더 큰 위험입니다. 타입 검사 없이 인자를 받는 가변 인자 함수와 포맷 문자열도 그렇습니다. `printf("%d", 3.0)`은 아무 경고 없이 컴파일됩니다. 이 밖에도 작은 메모리와 느린 기계에 맞추느라 안전을 양보했던 선택들이 전역 상태와 검사 없는 산술로 곳곳에 남아 있습니다.

문제는 이것들이 거의 모든 소프트웨어의 밑바닥에 박혀 있어서, 피하려면 그 위의 층을 새로 쌓아야 한다는 점입니다.

Rust가 자리를 넓히고 Zig 같은 새 언어도 나왔지만, C는 죽지 않았고 앞으로도 오랫동안 많은 것의 바탕을 맡을 것입니다. 언젠가는 대체되겠지만 그날은 생각보다 멀 수 있습니다. 그 남은 시간을 위해, 이제 C 위에 라이브러리를 새로 쌓을 때입니다. 다행히 지금은 AI라는 새 도구가 있습니다. 이 라이브러리도 AI와 함께 만들었고, 덕분에 혼자서는 불가능했을 규모의 작업을 할 수 있었습니다. 다만 사람에게 일을 맡길 때와 마찬가지로, 맡긴 일은 꼼꼼한 확인과 검사로 보충해야 합니다. 그래서 공개 API와 보안에 관한 결정은 사람이 내리고, 결과는 누가 썼느냐가 아니라 검사를 통과했느냐로 받아들입니다. OpenSSL·GnuTLS·MPFR 같은 독립 구현과의 대조, Wycheproof 시험 벡터, 유한 binary32 값 전부에 대한 변환 검사, ASan·UBSan과 할당 실패 주입, 상수 시간 검사, 컴파일해서 실행하는 매뉴얼 예제, 릴리스 전 Windows 실행이 그 검사이고, 검사가 잡아낸 실수도 [변경 이력](CHANGELOG.md)에 남깁니다. 그래도 이 검사들이 전문가의 외부 감사를 대신할 수는 없습니다. 특히 암호와 TLS처럼 실수가 곧 보안 사고로 이어지는 부분은 독립된 전문가의 검토가 꼭 필요하고, 이 일에는 도움이 절실합니다. 외부 감사는 아직 받지 못했으며, 앞으로 반드시 풀어야 할 숙제로 남아 있습니다.

Proven C는 명시적으로 넘기는 할당기, 길이를 가진 문자열과 뷰, 그리고 C23의 적극적 수용이라는 세 가지 생각을 밑바닥부터 들이기 위해 시작했고, 여기에 값으로 돌려주는 오류와 검사하는 정수 연산이 더해졌습니다. 작업은 점점 커져서 이제 네트워크 서버와 클라이언트, 텍스트와 숫자 처리, 명령줄 도구 같은 많은 프로그램의 기반이 될 수 있습니다. libc를 버리지 않고 그 옆에서 함께 씁니다. C의 한계를 넘어서는 큰 변화는 아닙니다. 조금 더 편리하고 조금 더 안전한 쪽으로의 변화이며, 그 비용을 시그니처에서 보고 조절할 수 있게 하려는 것입니다. 대가는 더 긴 코드이고, 아직 v0.x이며 외부 감사를 받지 않았습니다([정직한 적합성](#정직한-적합성-잘-맞는-곳과-멈추는-곳)).

> C 라이브러리 전체를 C23 기반으로 밑바닥부터 다시 쌓은 13개 라이브러리 스택입니다. 중심 규칙은 하나입니다: **메모리는 자기가 어디서 왔는지 알아야 합니다.**

- 버전: proven_c_lib-v0.154.1 · 표준: C23 · 라이선스: MIT · C 라이브러리 밖의 의존성 없음
- 버전은 v0.0.1(2026-09-04)부터 시맨틱 버전(`MAJOR.MINOR.PATCH`)을 따르며, 그 이전의 `v26.MM.DDx` 릴리스는 발표된 그대로 유지합니다.

---

## 배경

**[매뉴얼 웹으로 읽기](https://rubidus-api.github.io/proven_c_lib/ko/manual/)** · [9단계 튜토리얼](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-t-tutorial.html) · [처음 읽기 (0장)](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-00-start-here.html) · [English](README.md)

## 한눈에 보기: 짧은 C23 프로그램 하나

U8과 U16 문자열은 버퍼 전체를 사용하며 끝에 NUL을 붙이지 않습니다.
실수 포매터도 길이를 반환합니다. 뷰 또는 포인터와 길이를 함께 넘기세요. C 문자열이 필요하면
`proven_u8str_view_to_cstr`로 복사하고 같은 할당자로 해제합니다.
내용에 0이 있으면 변환을 거절합니다.

```c
#include "proven.h"

int main(void) {
    proven_allocator_t alloc = proven_heap_allocator();

    proven_result_u8str_t r = proven_u8str_create_from_view(alloc, PROVEN_LIT("hello"));
    if (!proven_is_ok(r.err))
        return 1;
    proven_u8str_t s = r.value;

    proven_fmt_result_t fr = proven_u8str_append_fmt_grow(alloc, &s, ", {}", PROVEN_ARG("world"));
    if (!proven_is_ok(fr.err)) {
        proven_u8str_destroy(alloc, &s);
        return 1;
    }

    proven_println("{}", PROVEN_ARG(proven_u8str_as_view(&s)));
    proven_u8str_destroy(alloc, &s);
    return 0;
}
```

구현 파일을 한 줄도 열어보기 전에 시그니처가 알려 주는 사실들:

- **명시적 소유권:** `alloc`을 호출자가 넘깁니다. 호출부 코드를 고치지 않고도 `proven_heap_allocator()`를 정적 버퍼 위의 arena나 pool로 갈아끼울 수 있습니다.
- **길이를 아는 문자열과 타입 안전 포매팅:** `PROVEN_LIT`은 컴파일 타임에 포인터+길이 뷰를 만들고, `PROVEN_ARG`는 `%s`나 `%d`를 믿는 대신 `_Generic`으로 인자마다 타입을 고릅니다.
- **`[[nodiscard]]`가 강제하는 값 오류:** 실패 가능한 함수는 `errno`나 조용한 잘림 대신 `proven_result_*_t` 또는 `proven_err_t`를 돌려주며, 공개 헤더 전체에 **1,307곳**의 `[[nodiscard]]`가 붙어 있습니다.
- **절단 대신 거절, 실패 원자성:** 버퍼에 들어가지 않는 입력은 깔끔하게 오류로 거절하고, 문서화된 확장 연산은 실패 시 기존 데이터를 그대로 보존합니다.

라이브러리 이름의 유래인 **포인터 출처(provenance)**와 `-O1` vs `-O2` 오컴파일 실증, 그리고 Pascal·C++·Rust·Zig와의 비교는 별도 문서에 담았습니다: **[왜 provenance인가](docs/why-provenance.ko.md)**.

---

## 실제 개발에서 체감되는 네 가지 이점

- **안전한 기본값(Security by default):** 길이 기반 뷰·복사(`PROVEN_ERR_OUT_OF_BOUNDS`), `_Generic` 포매팅(`-DPROVEN_FMT_CHECK_ARGS`), 체크 산술(`PROVEN_CKD_*`), 프로세스마다 무작위 키를 쓰는 SipHash 맵(HashDoS 방어), 최악 $O(n^2)$ 방어 인트로소트, 호출자 상한 강제 디코더, 상수시간 비교 `proven_mem_equal_ct`와 DCE 방지 `proven_mem_wipe`를 기본 경로로 제공합니다.
- **컴파일·테스트 단계의 버그 조기 포착:** `[[nodiscard]]` 1,307곳이 오류 묵살을 컴파일 단계에서 막고, `PROVEN_ALLOC_CHECK`는 타 할당기 해제·이중 해제·누수를 호출 지점에서 0 릴리스 비용으로 잡아내며, `PROVEN_HARDENED`는 풀과 맵의 오용을, `PROVEN_HTTP_STREAM_CHECKS`는 `on_done` 뒤에 쓰인 스트림을 잡아냅니다. 할당기를 주입하면 N번째 할당을 실패시킬 수 있어, 메모리 부족이 나는 모든 지점을 시험할 수 있습니다.
- **`errno` 없는 명시적 오류 흐름:** 실패 가능한 모든 함수가 `proven_err_t` 또는 `proven_result_*_t`를 반환하고, `proven_err_name()`/`_message()`가 할당 없는 정적 진단 문자열을 제공하며, 재할당은 실패 원자성을 지키고, `PROVEN_ERR_RESERVED_END`(`0x1000`) 약속으로 애플리케이션 오류 코드를 재매핑 없이 통합할 수 있습니다.
- **예측 가능한 자원 수명과 해제:** 호출부 수정 없이 `heap`을 `arena`로 바꿔 `proven_arena_reset()` 한 번으로 요청·파싱 단위 전체를 일괄 해제해 누수 클래스를 없애고, `proven_u8str_borrow()`로 힙 할당 없이 스택 버퍼 위에서 타입 안전 포매팅을 쓰며, 숨겨진 전역 상태·스레드 없이 결정적으로 종료합니다.

---

## 13개 라이브러리, 하나의 규약

`proven`은 `main`을 요구하는 프레임워크나 통짜 모놀리스가 아닙니다. 숨겨진 전역 상태가 없고, 스스로 스레드를 띄우지 않으며, 넘겨받은 할당기 없이는 아무것도 할당하지 않습니다. `proven_base`만(또는 그 안의 개별 번역 단위만) 골라 쓸 수도 있고, 필요한 나머지 라이브러리만 덧붙여 링크할 수도 있습니다.

| 라이브러리 | 경로 | 공개 헤더 | 다루는 범위 | 의존 대상 |
|---|---|---|---|---|
| **proven_base** | `include/`, `src/`, `platform/` | 37 + `proven.h` | 할당기(`heap`, `arena`, `pool`, `alloc_check`), `u8str`/`u16str`, `array`/`list`/`ring`/`spsc`/`map`, 인트로소트, FNV/SipHash/CRC-32, `random`, `url`, `unicode`(대소문자, NFC/NFD), `time`/`thread`/`job`/`coro` | libc (PAL 격리) |
| **proven_fs** | `fs/` | 6 + `proven_fs.h` | 프리스탠딩 경로 대수(`path.h`), 호스트 파일시스템 핸들(`fs.h`), 범위 제한 정규 핸들·샌드박스(`fs_scope.h`), 일괄 디렉터리 탐색(`fs_walk.h`), 스테이징 파일 연산·OS 휴지통(`fs_ops.h`), 디렉터리 변경 감시(`fs_watch.h`) | `proven_base` |
| **proven_proc** | `proc/` | 1 + `proven_proc.h` | 호스트 자식 프로세스(`proc.h`): null/파이프/상속/병합 표준 입출력 실행, 양방향 파이프 읽기, 대기, 종료, 프로세스 트리 종료 | `proven_base` |
| **proven_db** | `db/` | 2 + `proven_db.h` | 트랜잭션으로만 바뀌는 작은 타입 있는 표(`tdb.h`): 조건 검색, 해시 인덱스, 중복 금지 열, 텍스트 검색. 메모리나 파일에 두며, 쓰기 전 로그, 체크포인트, 비정상 종료 뒤의 복구, 백업. JSON Lines로 내보내고 가져오기. 여러 스레드가 데이터베이스 하나를 함께 쓰기(`tdb_server.h`) | `proven_base`, `proven_fs`, `proven_float` |
| **proven_io** | `io/` | 6 + `proven_io.h` | 바이트 입출력, 버퍼, 파일, 메모리 매핑, 표준 핸들 | base, 콘솔 서식 사용 시 fmt |
| **proven_fmt** | `fmt/` | 8 + `proven_fmt.h` | 정수, 문자열, 순차 포매팅, 인자 목록, 레코드 입력, Lua 5.4 패턴(`luapat.h`) | base, 실수 사용 시 float |
| **proven_float** | `float/` | 2 + `proven_float.h` | 십진 실수 입력과 출력 | base |
| **proven_math** | `math/` | 5 + `proven_math.h` | 전 타깃 비트 동일 `binary64`/`binary32` 연산(`float_ops.h`), 정확 반올림 `math.h` 초월함수 전군(`float_math.h`, FPU·정수 경로 비트 동일), 값 기반 `float_env.h`, C23 Annex G `complex.h` | `proven_base` |
| **proven_codec** | `codec/` | 3 + `proven_codec.h` | DEFLATE/zlib/gzip 양방향, Zstandard 양방향(레벨 1~22, 최대 1 GiB 윈도, 사전, LDM), Brotli 디코더(`PROVEN_NO_BROTLI`로 제외 가능) | `proven_base` |
| **proven_crypto** | `crypto/` | 16 + `proven_crypto.h` | SHA-2, SHA-3/SHAKE(`sha3.h`), ML-KEM(`mlkem.h`), OPAQUE 비밀번호 로그인(`opaque.h`), BLAKE2s/BLAKE2b, HMAC/HKDF/PBKDF2, Argon2id(`argon2.h`), SHA-1/MD5(레거시), AES-CBC/GCM, ChaCha20-Poly1305, X25519/ECDH/DH, Ed25519/ECDSA/RSA 서명, 엄격 DER, PKCS #12(`pkcs12.h`), X.509 검증 | `proven_base` |
| **proven_net** | `net/` | 18 + `proven_net.h` | 소켓, 완료 모델 `loop`(`epoll`/`kqueue`/`poll`/IOCP/`io_uring`), TLS 1.3/1.2(X25519MLKEM768), QUIC v1/v2(CUBIC/ECN/0-RTT), HTTP/1.1·2(HPACK)·3(QPACK), WebSocket(`permessage-deflate`), SSE, `stop`, 루프에서의 디렉터리 감시(`loop_fs_watch.h`) | base, fs, io, crypto, codec |
| **proven_locale** | `locale/` | 5 + `proven_locale.h` | 전역 상태 없이 전달하는 `const` 로케일 객체(657개 CLDR 로케일), 16종 달력, 복수형, ICU MessageFormat, 목록, 상대 시간, UCA 정렬 + 108종 tailoring | base, fmt, float |
| **proven_regex** | `regex/` | 1 + `proven_regex.h` | UTF-8 위의 정규식(Pike VM, `\1`..`\9`용 유계 백트래커): 코드 포인트 클래스, 인라인 플래그, 유니코드 줄 바꿈, 한 글자 전후방 탐색, `\zs`/`\ze`, 호출자가 정하는 단계와 메모리 상한 | `proven_base` |

`proven_base` 안에서 엔진·프로토콜 구현은 아래쪽 어휘·계약 계층(view, 할당자 인터페이스, `proven_err_t`, `proven_mem_wipe`, `time`)에, 애플리케이션 구현은 그 위 계층(`array`, `map`, `proven_u8str_t`, `arena`)에 주로 기댑니다. 각각 어디서 시작하면 되는지는 매뉴얼 0장에 있습니다.

---

## 주장이 아니라 게이트로 검증

| 영역 | 실제로 확인한 내용 |
|---|---|
| **빌드 및 새니타이저 게이트** | C23 (`-std=c23`, 안 되면 `-std=c2x`), `-Werror` (`strict-error`), ASan, UBSan, TSan, `PROVEN_FREESTANDING`; 12항목 교차 빌드 행렬(컴파일·링크만); Windows MinGW-w64 x86-64와 i686은 Windows 코드에 닿는 릴리스 전에 Windows 11에서 실행(마지막 전체 실행 v0.138.0: 양쪽에서 `fs_scope` 실패 3건, 고친 뒤 관련 테스트 57개를 다시 돌려 FAIL 0) |
| **테스트와 문서** | 전체 실행마다 테스트 실행 파일 256개(프리스탠딩 전용·벤치마크·교차 전용까지 테스트 파일 269개), 하나하나를 `TEST.md`가 설명; 매뉴얼의 예제 프로그램 270개는 릴리스 전마다 관리자 빌드가 컴파일하고 실행 |
| **10진 수 변환** | 유한 `binary32` 전수 **4,278,190,080개** 불일치 0건(호스트 `strtod`/`snprintf` 기준), 무작위 `binary64` **2,560,000,000개** 불일치 0건; x86-64 한 대에서 파싱은 glibc보다 약 1.15~1.7배, 최단 포맷은 약 3.7배 빠름([자세히, 영문](docs/float-correctness-and-performance.md)) |
| **수학 함수** | `float_math.h`의 함수 35개를 binary64와 binary32, FPU 경로와 정수 전용 경로 모두에서 GNU MPFR로 계산한 기대값과 대조 |
| **메모리 부족과 디코더 상한** | N = 1, 2, ...번째 할당을 실패시키며 교환 하나가 끝까지 돌 때까지 반복하는 테스트(HTTP 클라이언트, 이벤트 루프 등); 디코더는 출력·윈도·헤더 크기의 상한을 호출자에게서 받음 |
| **TLS·암호 내부 감사** | Wycheproof 10,514건(불일치 0), OpenSSL 4.1.1 차분 대조 1,160만 건(불일치 0), Valgrind 상수시간 taint(GCC/Clang `-O2`/`-O3`), CBC 레코드와 TLS 1.3 dudect 타이밍(GCC 최대 `|t|` 2.86), libFuzzer와 재생 실행 1억 2,450만 회(충돌·누수 0), 971칸 핸드셰이크 상태 행렬, OpenSSL/GnuTLS 상호운용 303/303 |
| **네트워크 규모** | 유휴 평문 HTTP 연결 하나가 힙 512 B 미만(Windows 576 B 미만); Linux 루프 하나가 연결 100,000개를 유지하고 그중 1%가 활동할 때 초당 155,000 요청 처리(루프백에서 한 번 측정) |

기록 안내: `RFC-XXXX`나 `B-XXX` 같은 라벨과 원시 측정 로그는 관리자의 비공개 기록을 가리키며 공개 문서에는 라벨로만 인용됩니다. 공개된 모든 수치의 근거 프로그램(`tests/test_bench_*.c`)과 단위·계약 테스트는 이 저장소에 있습니다.

---

## 정직한 적합성: 잘 맞는 곳과 멈추는 곳

**잘 맞는 프로젝트**
- 외부 의존성 없이 arena, 무복사 뷰, 명시적 오류 전파, 비트 동일 부동소수점·초월함수가 필요한 C23 컴파일러·언어 런타임·VM·CLI 도구·에디터.
- 임베디드 인접 코드 및 WASM (`PROVEN_FREESTANDING`, 정수 전용 수학 경로, 정적 버퍼 arena, 하드웨어 엔트로피 훅 교체).
- 코드의 간결함보다 감사 가능성과 테스트 용이성(ASan/UBSan + 할당기 주입 OOM 테스트)을 우선하는 장기 코드베이스.

**도입 전 반드시 알아야 할 한계**
- **MSVC 미지원:** C23 `<stdckdint.h>` 또는 GCC/Clang overflow builtin에 의존하므로 Windows 지원은 MinGW-w64에 한정됩니다.
- **macOS 실기 미검증:** POSIX와 `kqueue` 경로 코드는 있으나 macOS 장비에서 테스트 스위트를 실행한 적이 없습니다. Linux x86_64와 Windows MinGW-w64 외의 타깃은 컴파일 커버리지 중심입니다.
- **독립 외부 인간 보안 감사 부재:** 위의 내부 적대적 감사를 통과했지만 제3자 인간 암호 전문가의 외부 감사는 아직 없습니다. 오래 쓸 비대칭 키의 생성은 없으며, 비밀번호 해시는 Argon2id(RFC 9106, `argon2.h`)와 PBKDF2를 제공하고 Argon2i/Argon2d와 scrypt는 없습니다. Clang에서는 dudect의 X25519 측정이 도구 자체의 A/A 대조를 통과하지 못해, 그 경우는 taint 검사에 기댑니다. TLS 1.2는 기본으로 ECDHE와 AEAD 스위트만 쓰고 extended master secret을 요구하며, 인증서 폐기 확인은 없습니다. 능력 있는 공격자를 상대로 TLS에 기대는 프로그램이라면 감사받은 구현에서 TLS를 끝내십시오.
- **C 언어 천장과 장황함:** 호출마다 할당기를 넘기거나 `proven_result_*_t`를 검사해야 합니다. 빌린 뷰와 `PROVEN_ARRAY_GET` 포인터는 재할당 시 무효화되며 컴파일러의 borrow checker는 없습니다. `proven_u8str_t`는 할당기를 저장하지 않고 `array`/`map`은 저장하는 비대칭이 있으며, `list.h`의 `container_of`는 엄격한 provenance의 의도적 예외입니다. 엄격한 포인터 출처(provenance)를 다 보장한다고 주장하지는 않습니다. 문서화된 규약 아래, 보통의 호스트 C 구현에서 흔한 정의되지 않은 동작을 피하도록 설계했을 뿐입니다.
- **의도적 PAL 경계 및 `v0.x` 변동성:** `proven_proc`(`proc.h`)은 자식 프로세스 실행·파이프·대기·종료를 제공하며(원시 `fork`, PTY, 작업 제어, 셸 확장은 제외), `proven_fs`(`path.h`, `fs_scope.h`)는 프리스탠딩 경로 대수와 범위 제한 OS 경로 방어를 제공합니다. raw 터미널 제어(`termios`/VT), CLI 인자 파서, 로깅 프레임워크는 범위 밖입니다. `MAJOR == 0` 단계에서는 마이너 릴리스 사이에 구조체나 API가 움직일 수 있습니다.

---

## 아직 C 라이브러리에서 가져다 쓰는 것

C 라이브러리를 가리지 않고 그 옆에 섞여 씁니다. `main`을 요구하지 않고, `atexit` 핸들러를 등록하지 않으며, 프로세스를 바꾸는 일은 시킬 때만 합니다(종료 요청 감시 `stop.h`는 없앨 때까지 Ctrl-C와 SIGTERM을 받고, 없애면 전에 있던 것을 되돌립니다). 그리고 아직 곳곳에서 C 라이브러리에 기댑니다. 기본 할당기는 `malloc`, `calloc`, `realloc`, `free`이고, `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`, `strlen`을 부르며, `getenv`, `remove`, `rename`, `errno`를 씁니다. 프로그램은 C 런타임을 거쳐 시작하고, 스레드는 플랫폼의 것입니다. 파일, 콘솔, 시간, 소켓, 난수는 stdio를 거치지 않는 시스템 호출입니다. 익숙한 libc 호출마다 무엇을 대신 쓰는지는 [부록 D](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-00-start-here.html#15-부록-d-libc-대응표)에 있습니다.

## 실제로 프로젝트에 적용했을 때의 효용성

이 라이브러리를 들여온 프로젝트 스무 곳가량(그중 열셋쯤은 이 위에 지어졌습니다. 언어 런타임, 압축 파일·설치 패키지 도구, Windows 데스크톱 프로그램, 네트워크 서버, 조판 엔진)에서 얻은 것과 치른 값, 상류로 돌려보낸 요청을 별도 문서에 측정으로 정리했습니다. 처음의 `prov` 에디터 기록도 그대로 옮겨 두었습니다: **[실전의 proven](docs/in-practice.ko.md)**.

요약하면, 이득은 할당기 전달을 통한 테스트 용이성, 타입으로 막은 오류·문자열 버그 부류, 여러 OS를 위한 하나의 바닥, 프로젝트 안에 머무는 네트워크·암호 스택에 모였습니다. 그 자체로 빨라지지는 않고, 들여온 사본을 맞출 때마다 품이 들며, 조사한 프로젝트는 모두 같은 작성자의 것이라 독립적인 채택 사례가 아닙니다.

---

## 빠른 시작

```sh
cc nob.c -o nob     # 빌드 드라이버 1회 컴파일
./nob build         # 전체 라이브러리 빌드 및 테스트 스위트 실행
```

자주 쓰는 검증 모드(`./nob`만 실행하면 전체 명령 목록이 나옵니다):

```sh
./nob strict-error -cc clang
./nob asan -jobs 16
./nob ubsan -jobs 16
./nob tsan
./nob freestanding
./nob bench-float
```

스캐너에서 실수 입력을 제외하려면 `fmt/src/scan_float.c`를 컴파일할 때
`-DPROVEN_SCAN_NO_FLOAT`를 지정하세요. 이때 실수 입력은 `PROVEN_ERR_UNSUPPORTED`를
반환합니다. 출력 옵션 `PROVEN_FMT_NO_FLOAT`와는 독립적으로 동작합니다.

첫 예제는 다음과 같이 빌드합니다. 설치 디렉터리는 매번 새로 지정합니다.

```sh
sh scripts/build-modules.sh build/sdk base io fmt
cc -std=c23 -Ibuild/sdk/include app.c -Lbuild/sdk/lib \
  -lproven_io -lproven_fmt -lproven_base -pthread -lm -o app
```

실수 변환이 필요하면 설치 목록에 `float`를 추가하고 `-lproven_fmt` 뒤에
`-lproven_float`를 넣습니다. 이전 객체와 섞지 말고 전체를 다시 빌드합니다.
바이트 입출력에는 `<proven/byte_io.h>`, 정수 변환에는 `<proven/integer.h>`,
콘솔에는 `<proven/console.h>`를 사용합니다. [이전 안내](docs/counted-io.md)

---

## 다음 읽을거리

- **직접 쳐 보며 익히기:** [9개 프로그램 튜토리얼](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-t-tutorial.html)
- **전체 아키텍처와 libc 대응표(부록 D):** [0장 - 처음 읽기](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-00-start-here.html)
- **왜 provenance와 모던 C인가:** [왜 provenance인가](docs/why-provenance.ko.md)
- **실제 프로젝트에서의 효용과 비용:** [실전의 proven](docs/in-practice.ko.md)
- **온라인 매뉴얼 및 함수 검색:** [한국어](https://rubidus-api.github.io/proven_c_lib/ko/manual/index.html) · [English](https://rubidus-api.github.io/proven_c_lib/en/manual/index.html) · [프리스탠딩 가이드](https://rubidus-api.github.io/proven_c_lib/ko/manual/manual-freestanding.html)
- **심화 문서와 기준표:** [부동소수점 정확성과 성능 (영문)](docs/float-correctness-and-performance.md) · [테스트 매트릭스 (`TEST.md`)](TEST.md) · [변경 이력 (`CHANGELOG.md`)](CHANGELOG.md)
- **모듈 분리 마이그레이션 안내 (v0.111.0 / v0.113.0, 영문):** [migrating-to-proven-net.md](docs/migrating-to-proven-net.md) · [migrating-to-proven-crypto-and-codec.md](docs/migrating-to-proven-crypto-and-codec.md)

## 저작권과 라이선스

Copyright (c) 2026 rubidus <rubidus [at] gmail.com>.
**rubidus-api**(rubidus [at] gmail.com)가 개발했으며 **MIT 라이선스**([LICENSE](LICENSE))를 따릅니다. 저장소: https://github.com/rubidus-api/proven_c_lib

공개 헤더의 `*_internal`/`*_impl` 함수 일곱 개는 공개 매크로를 위한 `MACRO SUPPORT` 전용이므로, 도우미 함수가 아니라 매크로를 호출하십시오.
