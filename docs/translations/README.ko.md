# Fincept Terminal: 블룸버그 터미널 대체 무료 오픈소스 프로그램

**Fincept Terminal**은 Windows, macOS, Linux에서 쓰는 무료 오픈소스 금융 터미널입니다. 데스크톱 앱 하나로 주식 분석, AI 리서치, 백테스팅, 모의투자와 실거래, 옵션 가격 계산, 포트폴리오 위험 관리, 경제 데이터까지 다룹니다.

[**다운로드**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [설치 가이드](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![주식 분석 프로그램 Fincept Terminal의 대시보드 화면](../../images/Dashboard.png)

## 할 수 있는 일

| 작업 | 포함 기능 | 가이드 |
|---|---|---|
| 주식 분석 프로그램 | 기업 재무제표, DCF 가치평가, 종목 스크리너, 차트, 뉴스 | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| AI 주식 분석 | AI 에이전트 37개, 채팅, 본인의 LLM 키 또는 Ollama 로컬 모델 | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| 알고리즘 매매 | 코딩 없는 전략 빌더, 스캐너, 브로커 API | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| 백테스팅과 모의투자 | 엔진 5종, 워크포워드 테스트, 몬테카를로, 가상 계좌 | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| 옵션과 포트폴리오 | 옵션 가격 계산, 그릭스, 변동성 곡면, VaR, 포트폴리오 최적화 | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| 암호화폐 | 거래소 14곳, 호가창, Polymarket과 Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| 시장·경제 데이터 | 커넥터 204개, 그중 145개는 API 키 불필요 | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | 내 컴퓨터에서 도는 내장 MCP 서버 | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>가이드는 영어로 되어 있습니다.</sub>

## 한국 투자자를 위한 안내

- 한국거래소(KRX) 종목은 `.KS`를 붙입니다. 예: `005930.KS`
- 경제 데이터는 World Bank, OECD, IMF 등에서 가져올 수 있습니다.
- 한국 증권사와는 연결되지 않습니다. 리서치, 백테스팅, 모의투자(가상 자금)는 사용할 수 있습니다.
- 미국주식 분석 후 거래까지 하려면 Alpaca 또는 Interactive Brokers를 이용합니다. 가능 여부는 본인 계좌에 따라 다릅니다.

## 설치

| 운영체제 | 파일 |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| 그 밖의 Linux 배포판 | Flatpak |

모든 파일은 [릴리스 페이지](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest)에 있습니다. 처음 실행하면 무료 Fincept 계정을 만들어 로그인하고, 이후 앱이 자체 Python을 설치합니다. 소스에서 직접 빌드하려는 개발자는 [GETTING_STARTED](../GETTING_STARTED.md)를 참고하세요.

## 오픈소스와 Enterprise 중 무엇을 쓸까?

이 저장소는 학습, 개인 사용, 학술 연구를 위한 무료 AGPL-3.0 에디션이며 한 달에 한 번 릴리스됩니다. [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)는 기업과 전문가를 위한 비공개 에디션으로, 자체 데이터, AI 크레딧, 우선 지원을 제공합니다. 현재 가격은 [가격 페이지](https://finceptterminal.ai/pricing)에서 확인하세요.

## 자주 묻는 질문

**Fincept Terminal은 무료인가요?** 네. 직접 선택해 연결하는 데이터나 AI 서비스 비용만 내면 됩니다.

**진짜 블룸버그 터미널인가요?** 아닙니다. 독립 프로젝트입니다. 블룸버그 데이터와 블룸버그 채팅은 없지만 리서치, 분석, 트레이딩 기능을 갖추고 있습니다.

**코딩을 할 줄 알아야 하나요?** 아니요. 파이썬을 안다면 직접 만든 스크립트를 추가할 수 있습니다.

**퀀트 투자나 주식 자동매매 프로그램으로 쓸 수 있나요?** 전략 빌더, 스캐너, 백테스팅 프로그램, 모의투자 프로그램 기능이 있습니다. 다만 한국 증권사 연결은 없습니다.

## 데이터의 출처

**Fincept는 이 저장소의 코드를 소유할 뿐, 이를 통해 보는 시장 데이터는 소유하지 않습니다.** 터미널은 사용자의 컴퓨터에서 실행되는 소프트웨어이며, Fincept는 이를 통해 거래소 가격 데이터를 제공·판매·재판매하지 않습니다.

- **가격 데이터는 본인의 소스에서 옵니다.** NSE, BSE 등 모든 거래소의 시세, 차트, 호가창, 옵션 체인은 터미널이 사용자의 컴퓨터에서 직접 가져옵니다. 출처는 사용자가 고른 곳(본인의 증권 계좌, 거래소 공개 피드, Yahoo Finance 같은 제공업체)이며, 본인의 로그인 정보나 API 키를 사용합니다.
- **각 소스의 데이터에는 해당 소스의 규칙이 적용됩니다.** 거래소와 증권사는 보통 데이터를 본인 사용에 한해 허용합니다. 이를 공개적으로 보여 주거나 다른 사람에게 전달하려면 일반적으로 거래소의 라이선스가 필요합니다(NSE의 경우 NSE Data & Analytics). Kite Connect 같은 증권사 API는 개인 용도입니다.
- **Fincept 계정 기능**(로그인, Fincept 크레딧 기반 AI, 그리고 켜 둔 경우 본인의 관심 종목·포트폴리오 동기화)은 Fincept 서버를 사용합니다.

## 라이선스

**AGPL-3.0-or-later**, 전문은 [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE)에 있습니다.

개인 사용, 학습, 학술 연구에는 무료입니다. AGPL-3.0은 **관대한 라이선스가 아니라 강한 카피레프트**입니다. 수정한 빌드를 배포하거나 다른 사람이 접근하는 서비스로 운영하면, 변경 사항을 동일한 라이선스로 공개해야 합니다. 대부분의 법무팀에게는 이 한 줄에서 논의가 끝납니다. 그래서 기업들은 독점 라이선스이며 관리할 카피레프트 의무가 없는 **[Enterprise](https://finceptterminal.ai/enterprise)** 를 선택합니다. 배포하지 않는 개인 사용에는 아무 의무도 없습니다.

Fincept는 이 저장소에 대해 더 이상 별도의 상용 또는 학술 라이선스를 판매하지 않습니다. 상업적·기업·대학 용도는 **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** 가 담당합니다.

**상표.** "Fincept", "Fincept Terminal" 및 Fincept 로고는 Fincept Corporation의 상표입니다. 포크, 파생물, 리브랜딩 제품, 상용 제품에서 사용하려면 사전 서면 허가가 필요합니다.

<sub>Bloomberg와 Bloomberg Terminal은 Bloomberg Finance L.P.의 상표입니다. Fincept는 Bloomberg와 제휴 관계가 없습니다. 여기의 어떤 내용도 투자 조언이 아닙니다. · 영문 원본: [README.md](../../README.md)</sub>
