"""
Models Registry - Unified access to 40+ LLM providers

Provides lazy loading and standardized model creation.
"""

from typing import Dict, Any, Optional, List
import logging
import os

from finagent_core.model_facts import (
    is_official_endpoint,
    is_openai_reasoning,
    normalize_provider,
    reply_limit,
    temperature_to_send,
)

logger = logging.getLogger(__name__)

# The Anthropic SDK refuses a reply that does not stream when writing it may take
# more than ten minutes (3600 s per 128000 tokens), unless the client names its
# own timeout.
_ANTHROPIC_SDK_TOKENS_PER_S = 128000 / 3600
_ANTHROPIC_SDK_WAIT_S = 600

# Providers with an OpenAI-compatible API are asked through this class: the same
# address, key and request as the terminal's own chat, and no package of theirs.
_OPENAI_CHAT = "agno.models.openai.OpenAIChat"

# Sent where there is no key. Without one the OpenAI client takes OPENAI_API_KEY from
# the environment: the user's OpenAI key would go to another company's server.
_NO_KEY = "not-needed"


class ModelsRegistry:
    """
    Central registry for all Agno model providers.
    Handles API key management and model instantiation.
    """

    # Model providers and their configurations. Providers retire models: the ids
    # of the providers the terminal offers were in their documentation in December
    # 2026. The default only serves a caller that names no model.
    MODEL_CATALOG = {
        # OpenAI & Compatible
        "openai": {
            "class": "agno.models.openai.OpenAIChat",
            "models": ["gpt-6.2-sol", "gpt-6.3-astra", "gpt-6.1-terra", "gpt-6-luna"],
            "api_key_env": "OPENAI_API_KEY",
            "default_model": "gpt-6.2-sol",
        },
        "azure": {
            # The v1 API at the user's own address; a model is a deployment they named.
            "class": _OPENAI_CHAT,
            "models": [],
            "api_key_env": "AZURE_OPENAI_API_KEY",
            "default_model": None,
        },

        # Anthropic
        "anthropic": {
            "class": "agno.models.anthropic.Claude",
            "models": ["claude-opus-5-6", "claude-sonnet-5-6", "claude-haiku-5-5", "claude-fable-5-2", "claude-opus-5-5"],
            "api_key_env": "ANTHROPIC_API_KEY",
            "default_model": "claude-opus-5-6",
        },

        # Google
        "google": {
            "class": "agno.models.google.Gemini",
            "models": ["gemini-3.8-flash", "gemini-4-carbon", "gemini-4-neon", "gemini-4-hydrogen", "gemini-3.5-flash-lite"],
            "api_key_env": "GOOGLE_API_KEY",
            "default_model": "gemini-3.8-flash",
        },
        "vertexai": {
            "class": "agno.models.google.Gemini",
            # agno 2.x has no VertexAI class: Vertex AI is Gemini(vertexai=True).
            "init_kwargs": {"vertexai": True},
            "models": ["gemini-3.8-flash", "gemini-4-carbon"],
            "api_key_env": "GOOGLE_APPLICATION_CREDENTIALS",
            "default_model": "gemini-3.8-flash",
        },

        # Meta / Llama
        "meta": {
            "class": "agno.models.meta.Llama",
            "models": ["llama-3.3-70b", "llama-3.1-405b", "llama-3.1-70b", "llama-3.1-8b"],
            "api_key_env": "META_API_KEY",
            "default_model": "llama-3.3-70b",
        },

        # Groq (Fast inference)
        "groq": {
            "class": "agno.models.groq.Groq",
            "models": ["openai/gpt-oss-120b", "openai/gpt-oss-20b", "qwen/qwen3.8-27b"],
            "api_key_env": "GROQ_API_KEY",
            "default_model": "openai/gpt-oss-120b",
        },

        # Local Models
        "ollama": {
            "class": "agno.models.ollama.Ollama",
            "models": ["llama3.3", "llama3.2", "mistral", "mixtral", "codellama", "phi3", "gemma2", "qwen2.5"],
            "api_key_env": None,  # No API key needed
            "default_model": "llama3.3",
            "base_url": "http://localhost:11434",
        },
        "lmstudio": {
            "class": "agno.models.lmstudio.LMStudio",
            "models": [],  # Dynamic based on loaded models
            "api_key_env": None,
            "default_model": None,
            "base_url": "http://localhost:1234",
        },
        "llama_cpp": {
            "class": "agno.models.llama_cpp.LlamaCpp",
            "models": [],
            "api_key_env": None,
            "default_model": None,
        },
        "vllm": {
            "class": "agno.models.vllm.VLLM",
            "models": [],
            "api_key_env": None,
            "default_model": None,
        },

        # DeepSeek
        "deepseek": {
            "class": "agno.models.deepseek.DeepSeek",
            "models": ["deepseek-flash", "deepseek-v4-pro"],
            "api_key_env": "DEEPSEEK_API_KEY",
            "default_model": "deepseek-flash",
        },

        # Mistral
        "mistral": {
            "class": _OPENAI_CHAT,
            "models": ["mistral-large-latest", "mistral-5-flash", "mistral-small-latest", "mistral-5-nano"],
            "api_key_env": "MISTRAL_API_KEY",
            "default_model": "mistral-large-latest",
            "base_url": "https://api.mistral.ai/v1",
        },

        # Cohere
        "cohere": {
            "class": _OPENAI_CHAT,
            "models": ["command-a-plus-05-2026", "command-a-reasoning-08-2025", "command-a-03-2025",
                       "command-r7b-12-2024"],
            "api_key_env": "COHERE_API_KEY",
            "default_model": "command-a-plus-05-2026",
            "base_url": "https://api.cohere.ai/compatibility/v1",
        },

        # xAI (Grok)
        "xai": {
            "class": "agno.models.xai.xAI",
            "models": ["grok-4.7", "grok-4.6", "grok-4.5", "grok-4.3"],
            "api_key_env": "XAI_API_KEY",
            "default_model": "grok-4.7",
        },

        # Perplexity
        "perplexity": {
            "class": "agno.models.perplexity.Perplexity",
            "models": ["sonar-pro", "sonar", "sonar-reasoning-pro", "sonar-deep-research"],
            "api_key_env": "PERPLEXITY_API_KEY",
            "default_model": "sonar-pro",
        },

        # Together AI
        "together": {
            "class": "agno.models.together.Together",
            "models": ["zai-org/GLM-5.3", "deepseek-ai/DeepSeek-V4.1-Flash", "MiniMaxAI/MiniMax-M3.1-Flash"],
            "api_key_env": "TOGETHER_API_KEY",
            "default_model": "zai-org/GLM-5.3",
        },

        # Fireworks
        "fireworks": {
            "class": "agno.models.fireworks.Fireworks",
            "models": ["accounts/fireworks/models/kimi-k3", "accounts/fireworks/models/glm-5p3",
                       "accounts/fireworks/models/glm-5p3-flash"],
            "api_key_env": "FIREWORKS_API_KEY",
            "default_model": "accounts/fireworks/models/kimi-k3",
        },

        # Nvidia
        "nvidia": {
            "class": "agno.models.nvidia.Nvidia",
            "models": ["nvidia/nemotron-3-ultra-550b-a55b", "moonshotai/kimi-k3.1-pro", "z-ai/glm-5.3-flash"],
            "api_key_env": "NVIDIA_API_KEY",
            "default_model": "nvidia/nemotron-3-ultra-550b-a55b",
        },

        # AWS Bedrock
        "aws": {
            "class": "agno.models.aws.AwsBedrock",
            "models": ["global.anthropic.claude-opus-5-6", "amazon.nova-pro-v1:0"],
            "api_key_env": "AWS_ACCESS_KEY_ID",
            "default_model": "global.anthropic.claude-opus-5-6",
        },

        # IBM
        "ibm": {
            "class": "agno.models.ibm.WatsonX",
            "models": ["ibm/granite-13b-chat-v2"],
            "api_key_env": "IBM_API_KEY",
            "default_model": "ibm/granite-13b-chat-v2",
        },

        # Cerebras
        "cerebras": {
            "class": _OPENAI_CHAT,
            "models": ["gpt-oss-120b", "qwen-3.8-27b"],
            "api_key_env": "CEREBRAS_API_KEY",
            "default_model": "gpt-oss-120b",
            "base_url": "https://api.cerebras.ai/v1",
        },

        # SambaNova
        "sambanova": {
            "class": "agno.models.sambanova.Sambanova",
            "models": ["gpt-oss-120b", "MiniMax-M3.1-Flash", "GLM-5.3"],
            "api_key_env": "SAMBANOVA_API_KEY",
            "default_model": "gpt-oss-120b",
        },

        # HuggingFace
        "huggingface": {
            "class": _OPENAI_CHAT,
            "models": ["zai-org/GLM-5.4", "openai/gpt-oss-120b"],
            "api_key_env": "HF_TOKEN",
            "default_model": "zai-org/GLM-5.4",
            "base_url": "https://router.huggingface.co/v1",
        },

        # OpenRouter (Multi-provider)
        "openrouter": {
            "class": "agno.models.openrouter.OpenRouter",
            "models": ["anthropic/claude-sonnet-5.6", "openai/gpt-6.2-sol", "google/gemini-3.8-flash"],
            "api_key_env": "OPENROUTER_API_KEY",
            "default_model": "anthropic/claude-sonnet-5.6",
        },

        # Portkey (Multi-provider)
        "portkey": {
            "class": "agno.models.portkey.Portkey",
            "models": [],
            "api_key_env": "PORTKEY_API_KEY",
            "default_model": None,
        },

        # DeepInfra
        "deepinfra": {
            "class": "agno.models.deepinfra.DeepInfra",
            "models": ["zai-org/GLM-5.4", "deepseek-ai/DeepSeek-V4.1-Flash"],
            "api_key_env": "DEEPINFRA_API_KEY",
            "default_model": "zai-org/GLM-5.4",
        },

        # Nebius
        "nebius": {
            "class": "agno.models.nebius.Nebius",
            "models": [],
            "api_key_env": "NEBIUS_API_KEY",
            "default_model": None,
        },

        # SiliconFlow
        "siliconflow": {
            "class": "agno.models.siliconflow.Siliconflow",
            "models": [],
            "api_key_env": "SILICONFLOW_API_KEY",
            "default_model": None,
        },

        # Vercel AI SDK
        "vercel": {
            "class": "agno.models.vercel.V0",
            "models": [],
            "api_key_env": "VERCEL_API_KEY",
            "default_model": None,
        },

        # DashScope (Alibaba)
        "dashscope": {
            "class": "agno.models.dashscope.DashScope",
            "models": ["qwen3.7-plus", "qwen4-max", "qwen3.8-flash"],
            "api_key_env": "DASHSCOPE_API_KEY",
            "default_model": "qwen3.7-plus",
        },

        # InternLM
        "internlm": {
            "class": "agno.models.internlm.InternLM",
            "models": [],
            "api_key_env": "INTERNLM_API_KEY",
            "default_model": None,
        },

        # Fincept (Built-in custom endpoint)
        "fincept": {
            "class": "finagent_core.registries.fincept_model.FinceptChat",
            "models": ["fincept-llm"],
            "api_key_env": "FINCEPT_API_KEY",
            "default_model": "fincept-llm",
            "base_url": "https://api.finceptterminal.ai/research/llm",
        },
    }

    _loaded_models: Dict[str, Any] = {}

    @staticmethod
    def _reply_limit_field(provider: str, model_id: Optional[str], official: bool) -> str:
        """The constructor field that carries the reply limit for this provider's class."""
        if provider in ("google", "vertexai"):
            return "max_output_tokens"
        if provider in ("meta", "azure"):  # its class has no max_tokens; OpenAI's models at Azure refuse it
            return "max_completion_tokens"
        if provider == "openrouter":  # translates it for the model; the class sends 1024 unless told
            return "max_tokens"
        # OpenAI's reasoning models refuse max_tokens, behind a gateway too. OpenAI and
        # xAI have replaced it for every model; another OpenAI-compatible server may
        # only know the old name.
        if is_openai_reasoning(model_id) or provider == "xai" or (provider == "openai" and official):
            return "max_completion_tokens"
        return "max_tokens"

    @classmethod
    def create_model(
        cls,
        provider: str,
        model_id: Optional[str] = None,
        api_key: Optional[str] = None,
        api_keys: Optional[Dict[str, str]] = None,
        **kwargs
    ) -> Any:
        """
        Create a model instance.

        Args:
            provider: Provider name (e.g., 'openai', 'anthropic')
            model_id: Specific model ID (uses default if not provided)
            api_key: Direct API key
            api_keys: Dict of API keys
            **kwargs: Additional arguments. `temperature` and `max_tokens` are
                the user's settings (None = not set); model_facts decides what of
                them the model can be sent.

        Returns:
            Model instance

        Raises:
            ValueError: If provider not found or API key missing
        """
        # "gemini" is the label in Settings; the Agno class is catalogued as "google".
        provider_lower = normalize_provider(provider)

        if provider_lower not in cls.MODEL_CATALOG:
            # Unknown provider - treat as OpenAI-compatible with custom base_url
            # This supports custom endpoints like "fincept", "local-llm", etc.
            logger.info(f"Unknown provider '{provider}', treating as OpenAI-compatible endpoint")
            config = {
                "class": _OPENAI_CHAT,
                "models": [],
                "api_key_env": f"{provider.upper()}_API_KEY",
                "default_model": model_id,
            }
        else:
            config = cls.MODEL_CATALOG[provider_lower]

        # Resolve model ID
        final_model_id = model_id or config.get("default_model")
        if not final_model_id and config.get("models"):
            final_model_id = config["models"][0]

        # Resolve API key
        final_api_key = api_key
        if not final_api_key and api_keys:
            # Try provider-specific key first, then env_key from config
            final_api_key = api_keys.get(f"{provider.upper()}_API_KEY")
            if not final_api_key:
                env_key = config.get("api_key_env")
                if env_key:
                    final_api_key = api_keys.get(env_key)
            # Also try lowercase provider name as key
            if not final_api_key:
                final_api_key = api_keys.get(provider_lower)

        # Try environment variable as fallback
        if not final_api_key and config.get("api_key_env"):
            final_api_key = os.environ.get(config["api_key_env"])

        # Check if API key is required
        if config.get("api_key_env") and not final_api_key:
            logger.warning(f"No API key found for {provider}. Expected: {config['api_key_env']}")
        speaks_openai = config["class"] == _OPENAI_CHAT and provider_lower != "openai"
        if not final_api_key and (speaks_openai or provider_lower == "vllm"):
            final_api_key = _NO_KEY

        try:
            # Dynamic import (the probe turns a missing package into a reason
            # that names it, instead of a bare AttributeError/ImportError)
            from finagent_core.registries.availability import load_class
            class_path = config["class"]
            model_class = load_class(class_path)

            # Build constructor arguments
            # Agno models use 'id' for model identifier
            model_kwargs = dict(config.get("init_kwargs") or {})
            if final_model_id:
                model_kwargs["id"] = final_model_id

            if final_api_key:
                model_kwargs["api_key"] = final_api_key

            # Providers whose SDK constructors do NOT accept base_url
            NO_BASE_URL_PROVIDERS = {
                "google", "vertexai", "anthropic", "aws", "ibm", "meta",
            }

            # Providers whose SDK constructor names the endpoint `host` rather than
            # `base_url`. agno.models.ollama.Ollama takes host=... — passing base_url
            # raises "Ollama.__init__() got an unexpected keyword argument 'base_url'".
            HOST_NOT_BASE_URL_PROVIDERS = {"ollama"}

            # Always pop base_url from kwargs so it never leaks via catch-all
            kwarg_base_url = kwargs.pop("base_url", None)

            # Resolve the effective base_url (kwarg takes priority over api_keys dict)
            base_url_key = f"{provider.upper()}_BASE_URL"
            effective_base_url = (
                kwarg_base_url
                or (api_keys or {}).get(base_url_key)
                or (api_keys or {}).get(f"{provider_lower}_base_url")
                or config.get("base_url")
            )
            if speaks_openai:
                # Without an address OpenAIChat talks to api.openai.com, and without a
                # model it asks for OpenAI's: this provider's key would go to OpenAI.
                if not effective_base_url:
                    raise ValueError(f"no base URL is set for provider '{provider}'. "
                                     f"Enter it in Settings > LLM Configuration.")
                if not final_model_id:
                    raise ValueError(f"no model is chosen for provider '{provider}'. "
                                     f"Choose one in Settings > LLM Configuration.")

            asked_temperature = kwargs.pop("temperature", None)
            asked_limit = kwargs.pop("max_tokens", None)
            other_limit = kwargs.pop("max_completion_tokens", None)
            if asked_limit is None:
                asked_limit = other_limit
            official = is_official_endpoint(provider_lower, effective_base_url)
            if official and provider_lower in NO_BASE_URL_PROVIDERS:
                effective_base_url = None  # the provider's own address: its own class knows it

            # If a custom base_url is set for a provider that normally doesn't
            # accept one (e.g. anthropic with a MiniMax/OpenRouter-compatible
            # endpoint), redirect to OpenAIChat — the custom endpoint speaks
            # the OpenAI-compatible protocol, not the native SDK protocol.
            if effective_base_url and provider_lower in NO_BASE_URL_PROVIDERS:
                from agno.models.openai import OpenAIChat as _OAI
                import re as _re
                # Strip trailing provider-name path segments that were added by the
                # user's LLM settings UI (e.g. https://api.minimax.io/anthropic →
                # https://api.minimax.io/v1).  OpenAI SDK appends /chat/completions
                # itself, so any extra path suffix causes a 404.
                # Also ensure /v1 is present — custom endpoints need it and the
                # OpenAI SDK does NOT add it automatically.
                _cleaned_base_url = _re.sub(
                    r'/(anthropic|openai|google|gemini|mistral|cohere|claude|groq|meta)/?$',
                    '', effective_base_url.rstrip('/')
                )
                # Ensure /v1 suffix (add if missing, don't double-add)
                if not _cleaned_base_url.rstrip('/').endswith('/v1'):
                    _cleaned_base_url = _cleaned_base_url.rstrip('/') + '/v1'
                # Use standard role map — Agno's default maps "system"→"developer"
                # which is only valid for OpenAI o1/o3. Custom endpoints (MiniMax,
                # OpenRouter, etc.) expect the standard "system" role.
                _STANDARD_ROLE_MAP = {
                    "system": "system",
                    "user": "user",
                    "assistant": "assistant",
                    "tool": "tool",
                    "model": "assistant",
                }
                oai_kwargs = {"id": final_model_id, "base_url": _cleaned_base_url,
                              "role_map": _STANDARD_ROLE_MAP}
                oai_kwargs["api_key"] = final_api_key or _NO_KEY
                # What answers there is known by the model's name only, not by the
                # provider the user filed it under.
                oai_kwargs["temperature"] = temperature_to_send(None, final_model_id, asked_temperature)
                oai_kwargs[cls._reply_limit_field("", final_model_id, False)] = reply_limit(
                    None, final_model_id, asked_limit)
                logger.info(
                    f"Provider '{provider}' has custom base_url → redirecting to "
                    f"OpenAIChat(base_url={_cleaned_base_url}, id={final_model_id})"
                )
                return _OAI(**{k: v for k, v in oai_kwargs.items() if v is not None})

            if provider_lower not in NO_BASE_URL_PROVIDERS:
                if effective_base_url:
                    if provider_lower in HOST_NOT_BASE_URL_PROVIDERS:
                        model_kwargs["host"] = effective_base_url
                    else:
                        model_kwargs["base_url"] = effective_base_url

            # Temperature and reply limit, under the name this provider's class has
            temperature = temperature_to_send(provider_lower, final_model_id, asked_temperature)
            limit = reply_limit(provider_lower, final_model_id, asked_limit)

            if provider_lower in HOST_NOT_BASE_URL_PROVIDERS:
                # Ollama's constructor has no temperature/max_tokens fields — sampling
                # params ride in an `options` dict (num_predict is its max-tokens key).
                # Passing them top-level raises "unexpected keyword argument 'temperature'".
                ollama_options = dict(model_kwargs.pop("options", {}) or {})
                if temperature is not None:
                    ollama_options["temperature"] = temperature
                if limit is not None:
                    ollama_options["num_predict"] = limit
                if ollama_options:
                    model_kwargs["options"] = ollama_options
            else:
                if temperature is not None:
                    model_kwargs["temperature"] = temperature
                if limit is not None:
                    model_kwargs[cls._reply_limit_field(provider_lower, final_model_id, official)] = limit
                elif provider_lower == "perplexity":
                    model_kwargs["max_tokens"] = None  # the class asks for 1024 tokens unless told not to
                if provider_lower == "anthropic" and limit:
                    needed_s = limit / _ANTHROPIC_SDK_TOKENS_PER_S
                    if needed_s > _ANTHROPIC_SDK_WAIT_S:
                        model_kwargs["timeout"] = needed_s

            # Add remaining kwargs (filter out None values)
            for k, v in kwargs.items():
                if v is not None:
                    model_kwargs[k] = v

            # Agno's OpenAI-protocol models default their role_map to
            # {"system": "developer", ...}, which is ONLY valid for OpenAI's
            # o-series reasoning models. Standard gpt-* models and every
            # OpenAI-compatible endpoint (MiniMax, DeepSeek, OpenRouter, Groq,
            # Together, etc.) reject it with "invalid role: developer". Force the
            # standard role map for every OpenAI-protocol model except genuine
            # o-series ids.
            if "openai" in class_path.lower() and "role_map" not in model_kwargs:
                _mid = (final_model_id or "").lower()
                _is_o_series = _mid.startswith(("o1", "o3", "o4"))
                if not _is_o_series:
                    model_kwargs["role_map"] = {
                        "system": "system",
                        "user": "user",
                        "assistant": "assistant",
                        "tool": "tool",
                        "model": "assistant",
                    }

            model_instance = model_class(**model_kwargs)
            logger.debug(f"Created model: {provider}/{final_model_id}")

            return model_instance

        except ImportError as e:
            raise ImportError(f"Failed to import model provider '{provider}': {e}")
        except Exception as e:
            raise RuntimeError(f"Failed to create model '{provider}/{final_model_id}': {e}")

    @classmethod
    def list_providers(cls) -> List[str]:
        """List every catalogued provider (see unavailable_providers() for the
        ones whose package is not installed here)."""
        return list(cls.MODEL_CATALOG.keys())

    @classmethod
    def unavailable_providers(cls) -> Dict[str, str]:
        """{provider: reason} for every provider whose model class cannot load."""
        from finagent_core.registries.availability import class_static_reason
        out: Dict[str, str] = {}
        for name, cfg in cls.MODEL_CATALOG.items():
            reason = class_static_reason(cfg["class"])
            if reason:
                out[name] = reason
        return out

    @classmethod
    def list_models(cls, provider: str) -> List[str]:
        """List models for a provider"""
        provider_lower = provider.lower()
        if provider_lower not in cls.MODEL_CATALOG:
            return []
        return cls.MODEL_CATALOG[provider_lower].get("models", [])

    @classmethod
    def get_provider_info(cls, provider: str) -> Optional[Dict[str, Any]]:
        """Get information about a provider"""
        provider_lower = provider.lower()
        if provider_lower not in cls.MODEL_CATALOG:
            return None

        config = cls.MODEL_CATALOG[provider_lower]
        return {
            "name": provider_lower,
            "models": config.get("models", []),
            "default_model": config.get("default_model"),
            "api_key_env": config.get("api_key_env"),
            "local": config.get("api_key_env") is None,
        }

    @classmethod
    def get_default_model(cls, provider: str) -> Optional[str]:
        """Get default model for a provider"""
        provider_lower = provider.lower()
        if provider_lower not in cls.MODEL_CATALOG:
            return None
        return cls.MODEL_CATALOG[provider_lower].get("default_model")

    @classmethod
    def is_local_provider(cls, provider: str) -> bool:
        """Check if provider runs locally (no API key needed)"""
        provider_lower = provider.lower()
        if provider_lower not in cls.MODEL_CATALOG:
            return False
        return cls.MODEL_CATALOG[provider_lower].get("api_key_env") is None

    @classmethod
    def get_required_api_key(cls, provider: str) -> Optional[str]:
        """Get the required API key environment variable name"""
        provider_lower = provider.lower()
        if provider_lower not in cls.MODEL_CATALOG:
            return None
        return cls.MODEL_CATALOG[provider_lower].get("api_key_env")
