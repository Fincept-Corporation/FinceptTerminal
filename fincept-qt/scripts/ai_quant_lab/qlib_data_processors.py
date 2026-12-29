"""
AI Quant Lab - Data Processors Module
Complete implementation of Qlib data preprocessing and normalization

Features:
- Normalization (MinMax, ZScore, RobustZScore, CSZScore, CSRank)
- Data Cleaning (Dropna, Fillna, ProcessInf, TanhProcess)
- Filtering and Transformation
- Pipeline Processing
"""

import json
import sys
from pathlib import Path
import os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import fincept_json
from typing import Dict, List, Any, Optional, Union, Callable
import warnings
warnings.filterwarnings('ignore')

try:
    import pandas as pd
    import numpy as np
    from scipy import stats
    PANDAS_AVAILABLE = True
except ImportError:
    PANDAS_AVAILABLE = False
    pd = None
    np = None


class DataProcessor:
    """Base class for data processors"""

    def __init__(self, fields_group: str = "feature"):
        """
        Args:
            fields_group: Field group to process ('feature' or 'label')
        """
        self.fields_group = fields_group

    def __call__(self, df: pd.DataFrame) -> pd.DataFrame:
        """Process the dataframe"""
        return self.fit_transform(df)

    def fit(self, df: pd.DataFrame):
        """Fit processor to data"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Transform data"""
        raise NotImplementedError()

    def fit_transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Fit and transform data"""
        self.fit(df)
        return self.transform(df)


class MinMaxNorm(DataProcessor):
    """
    Min-Max Normalization.

    Scales features to [0, 1] range.
    """

    def __init__(self, fields_group: str = "feature"):
        super().__init__(fields_group)
        self.min_vals = None
        self.max_vals = None

    def fit(self, df: pd.DataFrame):
        """Calculate min and max values"""
        self.min_vals = df.min()
        self.max_vals = df.max()

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply min-max normalization"""
        if self.min_vals is None or self.max_vals is None:
            raise ValueError("Processor not fitted. Call fit() first.")

        # Avoid division by zero
        range_vals = self.max_vals - self.min_vals
        range_vals[range_vals == 0] = 1.0

        normalized = (df - self.min_vals) / range_vals
        return normalized


class ZScoreNorm(DataProcessor):
    """
    Z-Score Normalization.

    Standardizes features to have mean=0 and std=1.
    """

    def __init__(self, fields_group: str = "feature"):
        super().__init__(fields_group)
        self.mean_vals = None
        self.std_vals = None

    def fit(self, df: pd.DataFrame):
        """Calculate mean and std"""
        self.mean_vals = df.mean()
        self.std_vals = df.std()

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply z-score normalization"""
        if self.mean_vals is None or self.std_vals is None:
            raise ValueError("Processor not fitted. Call fit() first.")

        # Avoid division by zero
        std_vals = self.std_vals.copy()
        std_vals[std_vals == 0] = 1.0

        normalized = (df - self.mean_vals) / std_vals
        return normalized


class RobustZScoreNorm(DataProcessor):
    """
    Robust Z-Score Normalization.

    Uses median and MAD (Median Absolute Deviation) instead of mean and std.
    More robust to outliers.
    """

    def __init__(self, fields_group: str = "feature", clip: float = 3.0):
        super().__init__(fields_group)
        self.median_vals = None
        self.mad_vals = None
        self.clip = clip

    def fit(self, df: pd.DataFrame):
        """Calculate median and MAD"""
        self.median_vals = df.median()
        # MAD = median(|X - median(X)|)
        self.mad_vals = (df - self.median_vals).abs().median()

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply robust z-score normalization"""
        if self.median_vals is None or self.mad_vals is None:
            raise ValueError("Processor not fitted. Call fit() first.")

        # Avoid division by zero
        mad_vals = self.mad_vals.copy()
        mad_vals[mad_vals == 0] = 1.0

        # Robust z-score
        normalized = (df - self.median_vals) / (1.4826 * mad_vals)  # 1.4826 makes it consistent with std

        # Clip extreme values
        if self.clip is not None:
            normalized = normalized.clip(-self.clip, self.clip)

        return normalized


class CSZScoreNorm(DataProcessor):
    """
    Cross-Sectional Z-Score Normalization.

    Normalizes across the cross-section (across instruments) at each time point.
    """

    def __init__(self, fields_group: str = "feature"):
        super().__init__(fields_group)

    def fit(self, df: pd.DataFrame):
        """No fitting needed for cross-sectional normalization"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply cross-sectional z-score normalization"""
        # For each row (timestamp), normalize across columns (instruments)
        normalized = df.apply(lambda row: (row - row.mean()) / (row.std() + 1e-8), axis=1)
        return normalized


class CSRankNorm(DataProcessor):
    """
    Cross-Sectional Rank Normalization.

    Converts values to percentile ranks at each time point.
    Values in [0, 1] where 0 is lowest and 1 is highest.
    """

    def __init__(self, fields_group: str = "feature"):
        super().__init__(fields_group)

    def fit(self, df: pd.DataFrame):
        """No fitting needed for rank normalization"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply cross-sectional rank normalization"""
        # For each row, convert to percentile ranks
        normalized = df.apply(lambda row: row.rank(pct=True), axis=1)
        return normalized


class DropnaProcessor(DataProcessor):
    """
    Drop rows/columns with NaN values.
    """

    def __init__(self, fields_group: str = "feature", axis: int = 0, thresh: Optional[int] = None):
        """
        Args:
            fields_group: Field group to process
            axis: 0 to drop rows, 1 to drop columns
            thresh: Minimum number of non-NA values required
        """
        super().__init__(fields_group)
        self.axis = axis
        self.thresh = thresh

    def fit(self, df: pd.DataFrame):
        """No fitting needed"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Drop NA values"""
        return df.dropna(axis=self.axis, thresh=self.thresh)


class DropnaLabel(DataProcessor):
    """
    Drop rows where label is NaN.
    """

    def __init__(self):
        super().__init__(fields_group="label")

    def fit(self, df: pd.DataFrame):
        """No fitting needed"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Drop rows with NA labels"""
        return df.dropna()


class Fillna(DataProcessor):
    """
    Fill NaN values with specified method.
    """

    def __init__(self, fields_group: str = "feature", fill_value: float = 0.0, method: Optional[str] = None):
        """
        Args:
            fields_group: Field group to process
            fill_value: Value to fill NaNs with
            method: Method for filling ('ffill', 'bfill', None)
        """
        super().__init__(fields_group)
        self.fill_value = fill_value
        self.method = method

    def fit(self, df: pd.DataFrame):
        """No fitting needed"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Fill NA values"""
        if self.method is not None:
            return df.fillna(method=self.method)
        else:
            return df.fillna(self.fill_value)


class ProcessInf(DataProcessor):
    """
    Handle infinity values.

    Replaces inf/-inf with large/small values or NaN.
    """

    def __init__(self, fields_group: str = "feature", replace_value: Optional[float] = None):
        """
        Args:
            fields_group: Field group to process
            replace_value: Value to replace inf with (None = use NaN)
        """
        super().__init__(fields_group)
        self.replace_value = replace_value

    def fit(self, df: pd.DataFrame):
        """No fitting needed"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Process infinity values"""
        df = df.copy()

        if self.replace_value is None:
            # Replace with NaN
            df.replace([np.inf, -np.inf], np.nan, inplace=True)
        else:
            # Replace with specified value
            df.replace(np.inf, self.replace_value, inplace=True)
            df.replace(-np.inf, -self.replace_value, inplace=True)

        return df


class TanhProcess(DataProcessor):
    """
    Tanh-based outlier processing.

    Applies tanh transformation to reduce impact of outliers.
    """

    def __init__(self, fields_group: str = "feature", scale: float = 1.0):
        """
        Args:
            fields_group: Field group to process
            scale: Scale factor for tanh
        """
        super().__init__(fields_group)
        self.scale = scale

    def fit(self, df: pd.DataFrame):
        """No fitting needed"""
        pass

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply tanh transformation"""
        return np.tanh(df / self.scale) * self.scale


class WinsorizeProcessor(DataProcessor):
    """
    Winsorize data by capping extreme values.
    """

    def __init__(self, fields_group: str = "feature", lower: float = 0.01, upper: float = 0.99):
        """
        Args:
            fields_group: Field group to process
            lower: Lower percentile (e.g., 0.01 = 1%)
            upper: Upper percentile (e.g., 0.99 = 99%)
        """
        super().__init__(fields_group)
        self.lower = lower
        self.upper = upper
        self.lower_vals = None
        self.upper_vals = None

    def fit(self, df: pd.DataFrame):
        """Calculate winsorization thresholds"""
        self.lower_vals = df.quantile(self.lower)
        self.upper_vals = df.quantile(self.upper)

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply winsorization"""
        if self.lower_vals is None or self.upper_vals is None:
            raise ValueError("Processor not fitted. Call fit() first.")

        winsorized = df.copy()
        for col in df.columns:
            winsorized[col] = df[col].clip(self.lower_vals[col], self.upper_vals[col])

        return winsorized


class DataProcessorPipeline:
    """
    Pipeline for chaining multiple data processors.
    """

    def __init__(self, processors: List[DataProcessor]):
        """
        Args:
            processors: List of processors to apply in sequence
        """
        self.processors = processors

    def fit(self, df: pd.DataFrame):
        """Fit all processors"""
        data = df
        for processor in self.processors:
            processor.fit(data)
            data = processor.transform(data)

    def transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Apply all processors"""
        data = df
        for processor in self.processors:
            data = processor.transform(data)
        return data

    def fit_transform(self, df: pd.DataFrame) -> pd.DataFrame:
        """Fit and transform data"""
        self.fit(df)
        return self.transform(df)


class DataProcessingService:
    """
    Service for managing data processing pipelines.
    """

    def __init__(self):
        self.pipelines = {}
        self.processors_registry = {
            'minmax': MinMaxNorm,
            'zscore': ZScoreNorm,
            'robust_zscore': RobustZScoreNorm,
            'cs_zscore': CSZScoreNorm,
            'cs_rank': CSRankNorm,
            'dropna': DropnaProcessor,
            'fillna': Fillna,
            'process_inf': ProcessInf,
            'tanh': TanhProcess,
            'winsorize': WinsorizeProcessor
        }

    # {pipeline_id: {"processors": [processor config, ...], "created_at": ISO, "updated_at": ISO}}.
    # Files written before list/delete existed hold the bare processor list per id; both forms
    # are read (see _entry), and an entry is rewritten in the new form when it is next saved.
    @property
    def PIPELINES_FILE(self) -> Path:
        """<data root>/script-data/data_processors/pipelines.json (fincept_paths), resolved at
        use rather than at import; the ~/.fincept copy of releases is copied in once."""
        import fincept_paths
        return fincept_paths.user_data_file('data_processors', 'pipelines.json',
                                            legacy='data_processors/pipelines.json')

    @staticmethod
    def _entry(value: Any) -> Optional[Dict[str, Any]]:
        """A stored pipeline as {"processors", "created_at", "updated_at"}; None when unusable."""
        if isinstance(value, list):
            return {"processors": value, "created_at": None, "updated_at": None}
        if isinstance(value, dict) and isinstance(value.get("processors"), list):
            return {"processors": value["processors"], "created_at": value.get("created_at"),
                    "updated_at": value.get("updated_at")}
        return None

    def _load_all_pipeline_configs(self) -> Dict[str, Any]:
        try:
            with open(self.PIPELINES_FILE, 'r', encoding='utf-8') as f:
                data = json.load(f)
            return data if isinstance(data, dict) else {}
        except Exception:
            return {}

    def _write_all_pipeline_configs(self, data: Dict[str, Any]) -> None:
        """Atomic replace: a crash mid-write must not leave a truncated pipelines.json (which
        would read back as "no pipelines at all")."""
        import fincept_paths
        fincept_paths.atomic_write_text(self.PIPELINES_FILE, json.dumps(data, indent=2))

    def _load_pipeline_config(self, pipeline_id: str) -> Optional[List[Dict[str, Any]]]:
        entry = self._entry(self._load_all_pipeline_configs().get(pipeline_id))
        return entry["processors"] if entry else None

    def _save_pipeline_config(self, pipeline_id: str, processor_configs: List[Dict[str, Any]]) -> None:
        """Best-effort: a read-only home directory must not fail an otherwise valid create.
        Re-creating an existing id keeps its created_at and moves updated_at."""
        try:
            from datetime import datetime
            data = self._load_all_pipeline_configs()
            now = datetime.now().isoformat(timespec='seconds')
            old = self._entry(data.get(pipeline_id))
            data[pipeline_id] = {"processors": processor_configs,
                                 "created_at": (old or {}).get("created_at") or now,
                                 "updated_at": now}
            self._write_all_pipeline_configs(data)
        except Exception as e:
            print(f"Warning: could not persist pipeline '{pipeline_id}': {e}", file=sys.stderr)

    def list_pipelines(self) -> Dict[str, Any]:
        """Every saved pipeline, most recently created / updated first (entries saved before
        timestamps were recorded come last, by id)."""
        rows = []
        for pid, value in self._load_all_pipeline_configs().items():
            entry = self._entry(value)
            if entry is None:
                continue
            procs = [c for c in entry["processors"] if isinstance(c, dict)]
            rows.append({
                "id": pid,
                "processors": [c.get("type") for c in procs],
                "num_processors": len(procs),
                "processor_configs": procs,
                "created_at": entry["created_at"],
                "updated_at": entry["updated_at"],
            })
        rows.sort(key=lambda r: r["id"])
        rows.sort(key=lambda r: r["updated_at"] or r["created_at"] or "", reverse=True)
        return {"success": True, "pipelines": rows, "count": len(rows),
                "storage": str(self.PIPELINES_FILE)}

    def delete_pipeline(self, pipeline_id: Optional[str]) -> Dict[str, Any]:
        """Remove one saved pipeline. Unknown id -> a failure naming the saved ones."""
        if not pipeline_id or not isinstance(pipeline_id, str):
            return {"success": False, "error": "pipeline_id is required"}
        data = self._load_all_pipeline_configs()
        if pipeline_id not in data:
            known = ", ".join(sorted(data)) or "none saved"
            return {"success": False, "error": f"Pipeline {pipeline_id} not found (saved: {known})"}
        removed = self._entry(data.pop(pipeline_id))
        try:
            self._write_all_pipeline_configs(data)
        except Exception as e:
            return {"success": False, "error": f"Could not delete pipeline {pipeline_id}: {e}"}
        self.pipelines.pop(pipeline_id, None)
        return {"success": True, "pipeline_id": pipeline_id, "deleted": True,
                "processors": [c.get("type") for c in (removed or {}).get("processors", []) if isinstance(c, dict)],
                "remaining": len(data)}

    def create_pipeline(self,
                       pipeline_id: str,
                       processor_configs: List[Dict[str, Any]],
                       persist: bool = True) -> Dict[str, Any]:
        """
        Create a data processing pipeline.

        Args:
            pipeline_id: Unique pipeline identifier
            processor_configs: List of processor configurations
            persist: save it to PIPELINES_FILE (False: rebuilding a saved one for PROCESS DATA,
                     which must not rewrite the file or move its updated_at)

        Returns:
            Pipeline creation result
        """
        try:
            if not pipeline_id or not isinstance(pipeline_id, str):
                return {"success": False, "error": "pipeline_id is required"}
            if not processor_configs:
                return {"success": False, "error": "At least one processor is required"}

            processors = []
            for config in processor_configs:
                proc_type = config.get('type')
                if proc_type not in self.processors_registry:
                    return {
                        "success": False,
                        "error": f"Unknown processor type: {proc_type}"
                    }

                proc_class = self.processors_registry[proc_type]
                proc_params = {k: v for k, v in config.items() if k != 'type'}
                processor = proc_class(**proc_params)
                processors.append(processor)

            pipeline = DataProcessorPipeline(processors)
            self.pipelines[pipeline_id] = pipeline
            # Every CLI call is a fresh process, so an in-memory dict never survives
            # until PROCESS DATA; keep the processor configs on disk and rebuild.
            if persist:
                self._save_pipeline_config(pipeline_id, processor_configs)

            return {
                "success": True,
                "pipeline_id": pipeline_id,
                "num_processors": len(processors),
                "processors": [config.get('type') for config in processor_configs]
            }

        except Exception as e:
            return {
                "success": False,
                "error": f"Pipeline creation failed: {str(e)}"
            }

    def process_data(self,
                    pipeline_id: str,
                    data: pd.DataFrame,
                    fit: bool = True) -> Dict[str, Any]:
        """
        Process data through a pipeline.

        Args:
            pipeline_id: Pipeline to use
            data: Data to process
            fit: Whether to fit the pipeline first

        Returns:
            Processing result
        """
        if pipeline_id not in self.pipelines:
            stored = self._load_pipeline_config(pipeline_id)
            if stored is not None:
                rebuilt = self.create_pipeline(pipeline_id, stored, persist=False)
                if not rebuilt.get("success"):
                    return rebuilt
        if pipeline_id not in self.pipelines:
            return {
                "success": False,
                "error": f"Pipeline {pipeline_id} not found -- create it first in the Create Pipeline tab"
            }

        try:
            pipeline = self.pipelines[pipeline_id]

            if fit:
                processed_data = pipeline.fit_transform(data)
            else:
                processed_data = pipeline.transform(data)

            # Calculate statistics
            stats = {
                "input_shape": data.shape,
                "output_shape": processed_data.shape,
                "input_nulls": int(data.isnull().sum().sum()),
                "output_nulls": int(processed_data.isnull().sum().sum()),
                "input_mean": float(data.mean().mean()),
                "output_mean": float(processed_data.mean().mean()),
                "input_std": float(data.std().mean()),
                "output_std": float(processed_data.std().mean())
            }

            return {
                "success": True,
                "pipeline_id": pipeline_id,
                "processed_data": processed_data.to_dict(),
                "statistics": stats
            }

        except Exception as e:
            return {
                "success": False,
                "error": f"Data processing failed: {str(e)}"
            }

    def get_available_processors(self) -> Dict[str, Any]:
        """Get list of available processors"""
        return {
            "success": True,
            "processors": list(self.processors_registry.keys()),
            "descriptions": {
                "minmax": "Min-Max normalization [0, 1]",
                "zscore": "Z-Score normalization (mean=0, std=1)",
                "robust_zscore": "Robust Z-Score using median and MAD",
                "cs_zscore": "Cross-sectional Z-Score normalization",
                "cs_rank": "Cross-sectional rank normalization",
                "dropna": "Drop rows/columns with NaN",
                "fillna": "Fill NaN values",
                "process_inf": "Handle infinity values",
                "tanh": "Tanh-based outlier processing",
                "winsorize": "Cap extreme values at percentiles"
            }
        }


def _json_safe(obj):
    """Replace NaN / +-Infinity with None before json.dumps.

    Python emits them as bare ``NaN`` / ``Infinity`` tokens, which are not JSON: the
    terminal's parser rejects the WHOLE payload ("malformed JSON") over one empty cell.
    """
    if isinstance(obj, float):
        return obj if obj == obj and obj not in (float('inf'), float('-inf')) else None
    if isinstance(obj, dict):
        return {k: _json_safe(v) for k, v in obj.items()}
    if isinstance(obj, (list, tuple)):
        return [_json_safe(v) for v in obj]
    return obj


def main():
    """CLI interface"""
    if len(sys.argv) < 2:
        fincept_json.emit({"success": False, "error": "No command specified"})
        sys.exit(1)

    command = sys.argv[1]
    service = DataProcessingService()

    try:
        if command == "check_status":
            result = {
                "success": True,
                "pandas_available": PANDAS_AVAILABLE,
                "processors_available": len(service.processors_registry)
            }

        elif command == "list_processors":
            result = service.get_available_processors()

        elif command == "list_pipelines":
            result = service.list_pipelines()

        elif command == "delete_pipeline":
            params = json.loads(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2].strip() else {}
            result = service.delete_pipeline(params.get("pipeline_id"))

        elif command == "create_pipeline":
            params = json.loads(sys.argv[2])
            result = service.create_pipeline(
                params.get("pipeline_id"),
                params.get("processors", [])
            )

        elif command == "process_data":
            params = json.loads(sys.argv[2])
            import pandas as _pd
            df = _pd.DataFrame(params.get("data", {}))
            result = service.process_data(
                pipeline_id=params.get("pipeline_id"),
                data=df,
                fit=params.get("fit", True)
            )
            if result.get("success") and "data" in result:
                result["data"] = result["data"].to_dict() if hasattr(result["data"], "to_dict") else result["data"]

        else:
            result = {"success": False, "error": f"Unknown command: {command}"}

        fincept_json.emit(_json_safe(result))

    except Exception as e:
        fincept_json.emit({"success": False, "error": str(e)})
        sys.exit(1)


if __name__ == "__main__":
    if sys.argv[2:3] == ["--stdin"]:  # the terminal's way: a Windows command line ends at 32,767 characters
        sys.argv[2] = sys.stdin.read()
    main()
