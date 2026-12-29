# Fincept Terminal: Bloomberg Terminal का free और open-source विकल्प

**Fincept Terminal** Windows, macOS और Linux के लिए एक free और open-source फाइनेंशियल टर्मिनल है। यह ऐसा शेयर मार्केट सॉफ्टवेयर है जिसमें एक ही डेस्कटॉप ऐप से शेयर बाजार विश्लेषण, AI रिसर्च, backtesting, पेपर और लाइव ट्रेडिंग, options pricing, पोर्टफ़ोलियो रिस्क और आर्थिक डेटा पर काम होता है।

[**डाउनलोड करें**](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) · [इंस्टॉल गाइड](../guides/install-fincept-terminal-windows-mac-linux.md) · [Enterprise](https://finceptterminal.ai/enterprise) · [Discord](https://discord.gg/ae87a8ygbN) · [English](../../README.md)

![Fincept Terminal का डैशबोर्ड, शेयर मार्केट सॉफ्टवेयर की मुख्य स्क्रीन](../../images/Dashboard.png)

## आप इससे क्या कर सकते हैं

| काम | क्या मिलता है | गाइड |
|---|---|---|
| शेयरों का विश्लेषण | कंपनी के वित्तीय आंकड़े, DCF वैल्यूएशन, स्टॉक स्क्रीनर, चार्ट, समाचार | [Bloomberg Terminal alternative](../guides/bloomberg-terminal-alternative.md) |
| AI से शेयर विश्लेषण | 37 AI एजेंट, चैट, आपकी अपनी LLM key या Ollama से लोकल मॉडल | [AI stock analysis](../guides/ai-stock-analysis-agents.md) |
| एल्गो ट्रेडिंग सॉफ्टवेयर | बिना कोड के स्ट्रैटेजी बिल्डर, स्कैनर, ब्रोकर API | [Algo trading software](../guides/algorithmic-trading-software-broker-api.md) |
| Backtesting और पेपर ट्रेडिंग | पाँच इंजन, walk-forward टेस्ट, Monte Carlo, वर्चुअल अकाउंट | [Backtesting software](../guides/backtesting-paper-trading-software.md) |
| Options और पोर्टफ़ोलियो | Options pricing, Greeks, volatility surface, VaR, पोर्टफ़ोलियो ऑप्टिमाइज़ेशन | [Options pricing and DCF](../guides/options-pricing-dcf-portfolio-optimization.md) |
| क्रिप्टो | 14 एक्सचेंज, ऑर्डर बुक, Polymarket और Kalshi | [Crypto trading terminal](../guides/crypto-trading-terminal-prediction-markets.md) |
| मार्केट और आर्थिक डेटा | 204 कनेक्टर, जिनमें 145 को API key नहीं चाहिए | [Stock data](../guides/free-stock-market-data-api-python.md) · [Economic data](../guides/free-economic-data-api-fred-imf-world-bank.md) |
| Claude Code, Codex, Cursor | आपके अपने कंप्यूटर पर built-in MCP server | [MCP server](../guides/mcp-server-stock-market-data.md) |

<sub>सभी गाइड अंग्रेज़ी में हैं।</sub>

## भारतीय शेयर बाजार के लिए

- NSE के symbol `.NS` पर खत्म होते हैं (जैसे `RELIANCE.NS`) और BSE के `.BO` पर।
- ब्रोकर: Zerodha, Angel One, Upstox, Fyers, Dhan, Groww, Kotak Neo, ICICI Direct, IIFL, 5paisa, AliceBlue, Shoonya, Flattrade, Motilal Oswal, Paytm Money, Samco और Tradejini।
- ब्रोकर API की अपनी शर्तें और शुल्क लागू होते हैं।
- पेपर ट्रेडिंग ऐप की तरह आप वर्चुअल पैसे से अभ्यास कर सकते हैं। लाइव ट्रेडिंग आपके अपने ब्रोकर के ज़रिए असली पैसे से होती है।

## PC के लिए free इंस्टॉल

| सिस्टम | फ़ाइल |
|---|---|
| Windows 10 / 11 (x64) | `.exe` |
| macOS (Apple Silicon) | `.dmg` |
| Ubuntu 22.04+, Debian 12+ | `.deb` |
| अन्य Linux distributions | Flatpak |

सभी फ़ाइलें [releases page](https://github.com/Fincept-Corporation/FinceptTerminal/releases/latest) पर हैं। पहली बार शुरू करने पर आप एक free Fincept account बनाकर sign in करते हैं। इसके बाद ऐप अपना Python खुद इंस्टॉल करता है। डेवलपर source से build करने के लिए [GETTING_STARTED](../GETTING_STARTED.md) देखें।

## Open source या Enterprise?

यह रिपॉज़िटरी free AGPL-3.0 संस्करण है, जो सीखने, निजी उपयोग और शैक्षणिक शोध के लिए है। इसमें महीने में एक रिलीज़ आती है। [Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise) कंपनियों और प्रोफ़ेशनल्स के लिए निजी संस्करण है, जिसमें अपना डेटा, AI क्रेडिट और प्राथमिकता सपोर्ट मिलता है। मौजूदा कीमतें: [pricing page](https://finceptterminal.ai/pricing)।

## अक्सर पूछे जाने वाले सवाल

**क्या Fincept Terminal free है?** हाँ। आप केवल उन डेटा या AI सेवाओं के पैसे देते हैं जिन्हें आप खुद जोड़ते हैं।

**क्या यह असली Bloomberg Terminal है?** नहीं। यह एक स्वतंत्र प्रोजेक्ट है। इसमें Bloomberg का डेटा या Bloomberg chat नहीं है, लेकिन रिसर्च, विश्लेषण और ट्रेडिंग के काम इसमें हो जाते हैं।

**क्या कोडिंग आनी ज़रूरी है?** नहीं। अगर आप Python जानते हैं, तो अपनी scripts जोड़ सकते हैं।

**option chain कहाँ से आती है?** टर्मिनल इसे आपके कंप्यूटर पर सीधे उसी स्रोत से लाता है जिसे आप चुनते हैं, जैसे आपका ब्रोकर खाता, आपके अपने लॉगिन या API key से।

## डेटा कहाँ से आता है

**इस रिपॉज़िटरी के कोड का मालिक Fincept है, उस मार्केट डेटा का नहीं जो आप इससे देखते हैं।** टर्मिनल एक सॉफ़्टवेयर है जो आपके कंप्यूटर पर चलता है। Fincept इसके ज़रिए कोई एक्सचेंज प्राइस डेटा न देता है, न बेचता है, न दोबारा बेचता है।

- **कीमतें आपके अपने स्रोतों से आती हैं।** कोट, चार्ट, ऑर्डर बुक और ऑप्शन चेन, NSE, BSE या किसी भी दूसरे एक्सचेंज के लिए, टर्मिनल आपकी मशीन पर सीधे उसी स्रोत से लाता है जिसे आप चुनते हैं: आपका ब्रोकर खाता, किसी एक्सचेंज की सार्वजनिक फ़ीड, या Yahoo Finance जैसा प्रदाता, आपके अपने लॉगिन या API कुंजी से।
- **हर स्रोत के डेटा पर उसी के नियम लागू होते हैं।** एक्सचेंज और ब्रोकर आमतौर पर अपना डेटा केवल आपके निजी उपयोग के लिए देते हैं। उसे सार्वजनिक रूप से दिखाने या दूसरों को देने के लिए आमतौर पर एक्सचेंज से लाइसेंस चाहिए (NSE के लिए, NSE Data & Analytics से)। Kite Connect जैसे ब्रोकर API निजी उपयोग के लिए हैं।
- **Fincept खाते की सुविधाएँ**, यानी साइन-इन, Fincept क्रेडिट पर AI, और (अगर आप चालू करें तो) आपकी अपनी वॉचलिस्ट और पोर्टफ़ोलियो का सिंक, Fincept के सर्वर का उपयोग करती हैं।

## लाइसेंस

**AGPL-3.0-or-later**, पूरा पाठ [LICENSE](https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE) में।

निजी उपयोग, सीखने और शैक्षणिक शोध के लिए मुफ़्त। AGPL-3.0 **मज़बूत कॉपीलेफ्ट है, परमिसिव नहीं**: संशोधित बिल्ड वितरित करने पर, या उसे ऐसी सेवा के रूप में चलाने पर जिस तक दूसरे पहुँचते हों, आपको अपने बदलाव उसी लाइसेंस के तहत प्रकाशित करने होंगे। ज़्यादातर कानूनी टीमों के लिए बहस यहीं खत्म हो जाती है, इसीलिए कंपनियाँ **[Enterprise](https://finceptterminal.ai/enterprise)** लेती हैं, जो प्रोप्राइटरी है और जिसमें कोई कॉपीलेफ्ट दायित्व नहीं है। निजी, बिना वितरण वाले उपयोग पर कोई दायित्व नहीं है।

Fincept इस रिपॉज़िटरी के लिए अब अलग वाणिज्यिक या शैक्षणिक लाइसेंस नहीं बेचता। वाणिज्यिक, संस्थागत और विश्वविद्यालयीय ज़रूरतें **[Fincept Terminal Enterprise](https://finceptterminal.ai/enterprise)** से पूरी होती हैं।

**ट्रेडमार्क।** "Fincept", "Fincept Terminal" और Fincept लोगो, Fincept Corporation के ट्रेडमार्क हैं। किसी भी फोर्क, व्युत्पन्न, रीब्रांडेड या वाणिज्यिक उत्पाद में इनके उपयोग हेतु पूर्व लिखित अनुमति आवश्यक है।

<sub>Bloomberg और Bloomberg Terminal, Bloomberg Finance L.P. के ट्रेडमार्क हैं। Fincept का Bloomberg से कोई संबंध नहीं है। यहाँ दी गई कोई भी बात निवेश सलाह नहीं है। · मूल अंग्रेज़ी संस्करण: [README.md](../../README.md)</sub>
