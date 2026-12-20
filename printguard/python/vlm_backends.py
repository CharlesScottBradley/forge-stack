"""Airgapped Local Vision-Language Model Backend Abstraction.

Decouples PrintGuard's VLM perception from Apple Silicon MLX so the exact same
pipeline runs on:
  - Apple Silicon (`mlx`: strictly offline mlx-vlm with HF_HUB_OFFLINE=1)
  - Airgapped Linux + NVIDIA GPU / CPU servers (`vllm`, `llamacpp`, `ollama`,
    `openai-compat` speaking local OpenAI-compatible Vision Chat Completions)

Enforces a hard airgap guardrail:
  - Loopback hosts (`127.0.0.1`, `localhost`, `::1`, `127.0.0.0/8`) are permitted.
  - Private RFC-1918 / ULA on-prem LAN IPs require explicit `allow_lan=True`.
  - All public internet / cloud API domains and public IPs are unconditionally
    rejected with `AirgapViolationError`.
"""

from __future__ import annotations

import base64
import ipaddress
import json
import os
import time
import urllib.parse
import urllib.request
from abc import ABC, abstractmethod
from typing import Any, Dict, Optional, Tuple

DEFAULT_MLX_VLM_MODEL = "mlx-community/Qwen3-VL-8B-Instruct-4bit"


class AirgapViolationError(RuntimeError):
    """Raised whenever a non-airgapped or unauthorized network endpoint is requested."""


def validate_airgapped_endpoint(endpoint_url: str, allow_lan: bool = False) -> str:
    """Validate that an HTTP(S) endpoint is strictly loopback (or private LAN if allow_lan=True)."""
    if not endpoint_url or not isinstance(endpoint_url, str):
        raise AirgapViolationError("Empty VLM endpoint URL.")
    parsed = urllib.parse.urlparse(endpoint_url.strip())
    if parsed.scheme not in ("http", "https"):
        raise AirgapViolationError(f"Unsupported scheme '{parsed.scheme}' in endpoint '{endpoint_url}'.")
    host = (parsed.hostname or "").strip().lower()
    if not host:
        raise AirgapViolationError(f"Missing hostname in endpoint '{endpoint_url}'.")

    if host in ("localhost", "127.0.0.1", "::1"):
        return endpoint_url.strip()

    # Reject any non-localhost domain name outright (prevents DNS exfiltration to cloud APIs)
    try:
        ip = ipaddress.ip_address(host)
    except ValueError as exc:
        raise AirgapViolationError(
            f"Blocked non-loopback domain '{host}'. Cloud/public API endpoints are prohibited under ITAR airgap policy."
        ) from exc

    if ip.is_loopback:
        return endpoint_url.strip()

    if ip.is_private and not ip.is_global:
        if allow_lan:
            return endpoint_url.strip()
        raise AirgapViolationError(
            f"Private LAN endpoint '{host}' requires explicit allow_lan=True (--allow-lan-endpoint)."
        )

    raise AirgapViolationError(
        f"Blocked public IP endpoint '{host}'. External network endpoints are unconditionally prohibited."
    )


class BaseVLMBackend(ABC):
    """Common interface for strictly airgapped local vision-language backends."""

    backend_name: str = "base"
    model_id: str = ""
    load_ms: float = 0.0

    @abstractmethod
    def infer_image(self, image_path: str, prompt_text: str, max_tokens: int = 700) -> Tuple[str, float]:
        """Run deterministic (temperature=0.0) vision inference on a local image file.

        Returns `(raw_text, latency_ms)`.
        """


class MLXVLMBackend(BaseVLMBackend):
    """Strictly offline Apple Silicon MLX VLM backend (`HF_HUB_OFFLINE=1`)."""

    def __init__(self, model_id: str = DEFAULT_MLX_VLM_MODEL):
        os.environ["HF_HUB_OFFLINE"] = "1"
        os.environ["TRANSFORMERS_OFFLINE"] = "1"
        from mlx_vlm import generate, load  # type: ignore
        from mlx_vlm.prompt_utils import apply_chat_template  # type: ignore
        from mlx_vlm.utils import load_config  # type: ignore

        self.backend_name = "mlx"
        self.model_id = model_id
        self._generate = generate
        self._apply_chat_template = apply_chat_template
        t0 = time.perf_counter()
        self.model, self.processor = load(model_id)
        self.config = load_config(model_id)
        self.load_ms = round((time.perf_counter() - t0) * 1000.0, 2)

    def infer_image(self, image_path: str, prompt_text: str, max_tokens: int = 700) -> Tuple[str, float]:
        formatted = self._apply_chat_template(self.processor, self.config, prompt_text, num_images=1)
        t0 = time.perf_counter()
        out = self._generate(
            self.model,
            self.processor,
            formatted,
            [image_path],
            max_tokens=max_tokens,
            temperature=0.0,
            verbose=False,
        )
        lat_ms = (time.perf_counter() - t0) * 1000.0
        raw_text = str(getattr(out, "text", out))
        return raw_text, lat_ms


class OpenAICompatLocalVLMBackend(BaseVLMBackend):
    """Airgapped local OpenAI-compatible Vision Chat Completions client (vLLM, llama.cpp, Ollama)."""

    def __init__(
        self,
        endpoint_url: str,
        model_id: str = "Qwen/Qwen3-VL-8B-Instruct",
        backend_label: str = "openai-compat",
        allow_lan: bool = False,
        timeout_sec: float = 120.0,
    ):
        self.endpoint_url = validate_airgapped_endpoint(endpoint_url, allow_lan=allow_lan)
        self.allow_lan = allow_lan
        self.backend_name = backend_label
        self.model_id = model_id
        self.timeout_sec = timeout_sec
        self.load_ms = 0.0

        # Normalize to /v1/chat/completions if only base URL was supplied
        clean = self.endpoint_url.rstrip("/")
        if not clean.endswith("/chat/completions"):
            if clean.endswith("/v1"):
                clean = clean + "/chat/completions"
            else:
                clean = clean + "/v1/chat/completions"
        self.chat_url = clean

    def infer_image(self, image_path: str, prompt_text: str, max_tokens: int = 700) -> Tuple[str, float]:
        validate_airgapped_endpoint(self.chat_url, allow_lan=self.allow_lan)
        with open(image_path, "rb") as f:
            b64 = base64.b64encode(f.read()).decode("ascii")

        ext = os.path.splitext(image_path)[1].lower().lstrip(".")
        mime = "image/jpeg" if ext in ("jpg", "jpeg") else "image/png"

        payload: Dict[str, Any] = {
            "model": self.model_id,
            "temperature": 0.0,
            "max_tokens": int(max_tokens),
            "messages": [
                {
                    "role": "user",
                    "content": [
                        {"type": "image_url", "image_url": {"url": f"data:{mime};base64,{b64}"}},
                        {"type": "text", "text": prompt_text},
                    ],
                }
            ],
        }
        body = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(
            self.chat_url,
            data=body,
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        t0 = time.perf_counter()
        with urllib.request.urlopen(req, timeout=self.timeout_sec) as resp:
            resp_data = json.loads(resp.read().decode("utf-8"))
        lat_ms = (time.perf_counter() - t0) * 1000.0

        choices = resp_data.get("choices") or []
        if not choices:
            return "", lat_ms
        msg = choices[0].get("message") or {}
        content = msg.get("content", "")
        if isinstance(content, list):
            parts = [str(p.get("text", "")) for p in content if isinstance(p, dict)]
            content = "\n".join(parts)
        return str(content), lat_ms


def create_vlm_backend(
    backend: str = "mlx",
    model_id: Optional[str] = None,
    endpoint_url: Optional[str] = None,
    allow_lan: bool = False,
    timeout_sec: float = 120.0,
) -> BaseVLMBackend:
    """Factory creating an airgapped local VLM backend."""
    key = (backend or "mlx").strip().lower()
    if key == "mlx":
        return MLXVLMBackend(model_id=model_id or DEFAULT_MLX_VLM_MODEL)
    if key in ("openai-compat", "vllm", "llamacpp", "ollama"):
        default_urls = {
            "vllm": "http://127.0.0.1:8000/v1/chat/completions",
            "llamacpp": "http://127.0.0.1:8080/v1/chat/completions",
            "ollama": "http://127.0.0.1:11434/v1/chat/completions",
            "openai-compat": "http://127.0.0.1:8000/v1/chat/completions",
        }
        url = endpoint_url or default_urls[key]
        return OpenAICompatLocalVLMBackend(
            endpoint_url=url,
            model_id=model_id or "Qwen/Qwen3-VL-8B-Instruct",
            backend_label=key,
            allow_lan=allow_lan,
            timeout_sec=timeout_sec,
        )
    raise ValueError(f"Unsupported VLM backend '{backend}'. Expected one of: mlx, vllm, llamacpp, ollama, openai-compat.")
