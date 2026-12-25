"""
Models Registry - Unified access to 40+ LLM providers

Provides lazy loading and standardized model creation.
"""

from typing import Dict, Any, Optional, List
import logging
import os

logger = logging.getLogger(__name__)


class ModelsRegistry:
    """
    Central registry for all Agno model providers.
    Handles API key management and model instantiation.
    """

    # Model providers and their configurations
    MODEL_CATALOG = {
        # OpenAI & Compatible
        "openai": {
            "class": "agno.models.openai.OpenAIChat",
            "models": ["gpt-4o", "gpt-4o-mini", "gpt-4-turbo", "gpt-4", "gpt-3.5-turbo", "o1", "o1-mini", "o1-preview"],
            "api_key_env": "OPENAI_API_KEY",
            "default_model": "gpt-4o-mini",
        },
        "azure": {
            "class": "agno.models.azure.AzureOpenAI",
            "models": ["gpt-4o", "gpt-4-turbo", "gpt-4", "gpt-35-turbo"],
            "api_key_env": "AZURE_OPENAI_API_KEY",
            "default_model": "gpt-4o",
        },

        # Anthropic
        "anthropic": {
            "class": "agno.models.anthropic.Claude",
            "models": ["claude-sonnet-4-5-20250514", "claude-opus-4-5", "claude-3-5-sonnet-20241022", "claude-3-haiku-20240307"],
            "api_key_env": "ANTHROPIC_API_KEY",
            "default_model": "claude-sonnet-4-5-20250514",
        },

        # Google
        "google": {
            "class": "agno.models.google.Gemini",
            "models": ["gemini-2.0-flash", "gemini-2.5-flash", "gemini-2.5-pro", "gemini-1.5-pro", "gemini-1.5-flash"],
            "api_key_env": "GOOGLE_API_KEY",
            "default_model": "gemini-2.0-flash",
        },
        "vertexai": {
            "class": "agno.models.google.Gemini",
            # agno 2.x has no VertexAI class: Vertex AI is Gemini(vertexai=True).
            "init_kwargs": {"vertexai": True},
            "models": ["gemini-1.5-pro", "gemini-1.5-flash"],
            "api_key_env": "GOOGLE_APPLICATION_CREDENTIALS",
            "default_model": "gemini-1.5-pro",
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
            "models": ["llama-3.3-70b-versatile", "llama-3.1-70b-versatile", "mixtral-8x7b-32768", "gemma2-9b-it"],
            "api_key_env": "GROQ_API_KEY",
            "default_model": "llama-3.3-70b-versatile",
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
            "models": ["deepseek-chat", "deepseek-coder", "deepseek-reasoner"],
            "api_key_env": "DEEPSEEK_API_KEY",
            "default_model": "deepseek-chat",
        },

        # Mistral
        "mistral": {
            "class": "agno.models.mistral.MistralChat",
            "models": ["mistral-large-latest", "mistral-medium-latest", "mistral-small-latest", "codestral-latest"],
            "api_key_env": "MISTRAL_API_KEY",
            "default_model": "mistral-large-latest",
        },

        # Cohere
        "cohere": {
            "class": "agno.models.cohere.Cohere",
            "models": ["command-r-plus", "command-r", "command-light"],
            "api_key_env": "COHERE_API_KEY",
            "default_model": "command-r-plus",
        },

        # xAI (Grok)
        "xai": {
            "class": "agno.models.xai.xAI",
            "models": ["grok-2", "grok-2-mini", "grok-beta"],
            "api_key_env": "XAI_API_KEY",
            "default_model": "grok-2",
        },

        # Perplexity
        "perplexity": {
            "class": "agno.models.perplexity.Perplexity",
            "models": ["llama-3.1-sonar-large-128k-online", "llama-3.1-sonar-small-128k-online"],
            "api_key_env": "PERPLEXITY_API_KEY",
            "default_model": "llama-3.1-sonar-large-128k-online",
        },

        # Together AI
        "together": {
            "class": "agno.models.together.Together",
            "models": ["meta-llama/Llama-3.3-70B-Instruct-Turbo", "mistralai/Mixtral-8x22B-Instruct-v0.1"],
            "api_key_env": "TOGETHER_API_KEY",
            "default_model": "meta-llama/Llama-3.3-70B-Instruct-Turbo",
        },

        # Fireworks
        "fireworks": {
            "class": "agno.models.fireworks.Fireworks",
            "models": ["accounts/fireworks/models/llama-v3p1-405b-instruct"],
            "api_key_env": "FIREWORKS_API_KEY",
            "default_model": "accounts/fireworks/models/llama-v3p1-405b-instruct",
        },

        # Nvidia
        "nvidia": {
            "class": "agno.models.nvidia.Nvidia",
            "models": ["meta/llama-3.1-405b-instruct", "nvidia/nemotron-4-340b-instruct"],
            "api_key_env": "NVIDIA_API_KEY",
            "default_model": "meta/llama-3.1-405b-instruct",
        },

        # AWS Bedrock
        "aws": {
            "class": "agno.models.aws.AwsBedrock",
            "models": ["anthropic.claude-3-5-sonnet-20241022-v2:0", "amazon.titan-text-express-v1"],
            "api_key_env": "AWS_ACCESS_KEY_ID",
            "default_model": "anthropic.claude-3-5-sonnet-20241022-v2:0",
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
            "class": "agno.models.cerebras.Cerebras",
            "models": ["llama3.1-70b", "llama3.1-8b"],
            "api_key_env": "CEREBRAS_API_KEY",
            "default_model": "llama3.1-70b",
        },

        # SambaNova
        "sambanova": {
            "class": "agno.models.sambanova.Sambanova",
            "models": ["Meta-Llama-3.1-405B-Instruct"],
            "api_key_env": "SAMBANOVA_API_KEY",
            "default_model": "Meta-Llama-3.1-405B-Instruct",
        },

        # HuggingFace
        "huggingface": {
            "class": "agno.models.huggingface.HuggingFace",
            "models": [],
            "api_key_env": "HUGGINGFACE_API_KEY",
            "default_model": None,
        },

        # OpenRouter (Multi-provider)
        "openrouter": {
            "class": "agno.models.openrouter.OpenRouter",
            "models": ["anthropic/claude-sonnet-4-5", "openai/gpt-4o", "google/gemini-2.0-flash"],
            "api_key_env": "OPENROUTER_API_KEY",
            "default_model": "anthropic/claude-sonnet-4-5",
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
            "models": ["meta-llama/Llama-3.3-70B-Instruct"],
            "api_key_env": "DEEPINFRA_API_KEY",
            "default_model": "meta-llama/Llama-3.3-70B-Instruct",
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
            "models": ["qwen-max", "qwen-plus", "qwen-turbo"],
            "api_key_env": "DASHSCOPE_API_KEY",
            "default_model": "qwen-max",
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
            **kwargs: Additional arguments (temperature, max_tokens, etc.)

        Returns:
            Model instance

        Raises:
            ValueError: If provider not found or API key missing
        """
        provider_lower = provider.lower()

        # Normalise provider aliases so users can configure "gemini" in Settings
        # (which is the UI label) and still get the correct Agno Gemini class.
        _PROVIDER_ALIASES = {
            "gemini": "google",
            "claude": "anthropic",
            "gpt": "openai",
        }
        provider_lower = _PROVIDER_ALIASES.get(provider_lower, provider_lower)

        if provider_lower not in cls.MODEL_CATALOG:
            # Unknown provider - treat as OpenAI-compatible with custom base_url
            # This supports custom endpoints like "fincept", "local-llm", etc.
            logger.info(f"Unknown provider '{provider}', treating as OpenAI-compatible endpoint")
            config = {
                "class": "agno.models.openai.OpenAIChat",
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
                "google", "vertexai", "anthropic", "aws", "ibm",
                "cohere", "meta", "cerebras", "sambanova", "nebius",
                "internlm", "dashscope", "siliconflow",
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
                or config.get("base_url")
            )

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
                if final_api_key:
                    oai_kwargs["api_key"] = final_api_key
                if "temperature" in kwargs:
                    oai_kwargs["temperature"] = kwargs.pop("temperature")
                if "max_tokens" in kwargs:
                    oai_kwargs["max_tokens"] = kwargs.pop("max_tokens")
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

            # Add optional parameters with provider-specific name mapping
            # Google Gemini uses max_output_tokens instead of max_tokens
            USES_MAX_OUTPUT_TOKENS = {"google", "vertexai"}

            if provider_lower in HOST_NOT_BASE_URL_PROVIDERS:
                # Ollama's constructor has no temperature/max_tokens fields — sampling
                # params ride in an `options` dict (num_predict is its max-tokens key).
                # Passing them top-level raises "unexpected keyword argument 'temperature'".
                ollama_options = dict(model_kwargs.pop("options", {}) or {})
                temp = kwargs.pop("temperature", None)
                if temp is not None:
                    ollama_options["temperature"] = temp
                max_tok = kwargs.pop("max_tokens", None)
                if max_tok is not None:
                    ollama_options["num_predict"] = max_tok
                max_ctok = kwargs.pop("max_completion_tokens", None)
                if max_ctok is not None:
                    ollama_options.setdefault("num_predict", max_ctok)
                if ollama_options:
                    model_kwargs["options"] = ollama_options
            else:
                if "temperature" in kwargs:
                    model_kwargs["temperature"] = kwargs.pop("temperature")
                if "max_tokens" in kwargs:
                    max_tok = kwargs.pop("max_tokens")
                    if max_tok is not None:
                        if provider_lower in USES_MAX_OUTPUT_TOKENS:
                            model_kwargs["max_output_tokens"] = max_tok
                        else:
                            model_kwargs["max_tokens"] = max_tok
                if "max_completion_tokens" in kwargs:
                    model_kwargs["max_completion_tokens"] = kwargs.pop("max_completion_tokens")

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
