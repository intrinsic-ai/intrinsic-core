# Copyright 2026 Intrinsic Innovation LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

"""Provides methods to handle API keys for authentication.

This file implements a subset of the
`//intrinsic/tools/inctl/auth/auth.go` authorization library.
The implementation only contains methods to read the keys in Python.
Login etc. is handled by the inctl CLI.
"""

import dataclasses
import datetime
import json
import logging
import os.path
import threading
from typing import Dict
from typing import Optional
from typing import TextIO
from typing import Tuple
import urllib.error
import urllib.request

import grpc
import retrying

from intrinsic.kubernetes.acl.py import jwt
from intrinsic.util.grpc import userconfig

# LINT.IfChange
ALIAS_DEFAULT_TOKEN = "default"
AUTH_CONFIG_EXTENSION = ".user-token"
STORE_DIRECTORY = "intrinsic/projects"
ORG_STORE_DIRECTORY = "intrinsic/organizations"
ENV_STORE_DIRECTORY = "intrinsic/environments"
PROJECT_ENV_INDEX_FILE = "projects.json"
# LINT.ThenChange(//intrinsic_sdk/intrinsic/tools/inctl/auth/auth.go, //intrinsic_sdk/intrinsic/util/grpc/auth.cc)

ENV_PROD = "prod"
ENV_STAGING = "staging"
ENV_DEV = "dev"

_PORTAL_DOMAINS = {
    ENV_PROD: "flowstate.intrinsic.ai",
    ENV_STAGING: "flowstate-qa.intrinsic.ai",
    ENV_DEV: "flowstate-dev.intrinsic.ai",
}

_MIN_TOKEN_LIFETIME = datetime.timedelta(minutes=1)


def portal_domain(env: str) -> str:
  """Returns the Flowstate portal domain for the given environment."""
  if env not in _PORTAL_DOMAINS:
    raise ValueError(f"Unknown environment: {env}")
  return _PORTAL_DOMAINS[env]


def lookup_project_env(project_name: str) -> Optional[str]:
  """Looks up the validated environment for `project_name` in the local index.

  Returns None if the index does not exist, cannot be parsed, does not contain
  `project_name`, or records an unrecognized environment value.

  Args:
    project_name: name of the GCP project.

  Returns:
    Validated environment name ('prod', 'staging', or 'dev'), or None.
  """
  index_file_name = os.path.join(
      userconfig.get_user_config_dir(),
      ENV_STORE_DIRECTORY,
      PROJECT_ENV_INDEX_FILE,
  )
  try:
    with open(index_file_name, "r", encoding="utf-8") as f:
      index = json.load(f)
  except (FileNotFoundError, OSError, ValueError):
    return None
  if isinstance(index, dict):
    env = index.get(project_name)
    if isinstance(env, str) and env in _PORTAL_DOMAINS:
      return env
  return None


def resolve_project_env(project_name: str) -> str:
  """Resolves the environment for `project_name` from the local index.

  Defaults to 'prod' if the index does not exist, cannot be parsed, or does not
  contain a valid entry for `project_name`.

  Args:
    project_name: name of the GCP project.

  Returns:
    Environment name ('prod', 'staging', or 'dev').
  """
  return lookup_project_env(project_name) or ENV_PROD


class APIKeyTokenSource(grpc.AuthMetadataPlugin):
  """Provides a JWT token retrieved using an API key.

  Can be used as a gRPC AuthMetadataPlugin.
  """

  def __init__(
      self,
      api_key: str,
      portal_domain: str = "flowstate.intrinsic.ai",
  ):
    super().__init__()
    self._api_key = api_key
    self._portal_domain = portal_domain

    self._lock = threading.Lock()
    self._cached_token: str | None = None
    self._cached_expiry: datetime.datetime | None = None

  # Retry even "non-transient" errors like 401 as these can occur transiently.
  # http://b/504966163
  @retrying.retry(
      stop_max_attempt_number=4,
      wait_exponential_multiplier=1000,
      wait_jitter_max=1000,
      retry_on_exception=lambda e: isinstance(e, urllib.error.URLError),
  )
  def _exchange_token(self) -> str:
    url = f"https://{self._portal_domain}/api/v1/accountstokens:idtoken"
    data = json.dumps({"api_key": self._api_key, "do_fan_out": True}).encode(
        "utf-8"
    )

    headers = {
        "Content-Type": "application/json",
        "User-Agent": "sbl/1.0 (py, urllib)",
    }

    req = urllib.request.Request(url, data=data, headers=headers, method="POST")

    try:
      with urllib.request.urlopen(req, timeout=10) as response:
        res_data = json.loads(response.read().decode("utf-8"))
        return res_data["idToken"]
    except Exception as e:
      logging.warning("Failed to call accounts service: %s", e)
      raise

  def _get_now_utc(self) -> datetime.datetime:
    # Allows mocking the current time in unit tests, avoiding:
    #  TypeError: cannot set 'now' attribute of immutable type 'datetime.datetime'
    return datetime.datetime.now(datetime.timezone.utc)

  def token(self) -> str:
    """Returns the cached JWT, fetching it from the portal if expired or missing."""
    now = self._get_now_utc()
    with self._lock:
      if (
          self._cached_token is None
          or self._cached_expiry is None
          or self._cached_expiry - _MIN_TOKEN_LIFETIME < now
      ):
        token = self._exchange_token()
        self._cached_token = token
        self._cached_expiry = jwt.ExpiresAt(token)
      return self._cached_token

  def __call__(self, context, callback):
    try:
      token = self.token()
      callback((("cookie", f"auth-proxy={token}"),), None)
    except Exception as e:
      # gRPC wants the exception in the callback:
      # https://grpc.github.io/grpc/python/grpc.html#grpc.AuthMetadataPluginCallback
      callback(None, e)


@dataclasses.dataclass()
class ProjectToken:
  """Contains an API key and corresponding helpers."""

  api_key: str
  valid_until: Optional[datetime.datetime] = None

  def validate(self) -> None:
    if self.valid_until is not None:
      if datetime.datetime.now() > self.valid_until:
        raise AttributeError(f"project token expired: {self.valid_until}")

  def get_request_metadata(self) -> Tuple[Tuple[str, str], ...]:
    self.validate()
    return (("authorization", "Bearer " + self.api_key),)

  def as_id_token_credentials(
      self,
      portal_domain: str = "flowstate.intrinsic.ai",
  ) -> APIKeyTokenSource:
    return APIKeyTokenSource(
        api_key=self.api_key,
        portal_domain=portal_domain,
    )


@dataclasses.dataclass()
class ProjectConfiguration:
  """Contains a list of API keys for a given project."""

  name: str
  tokens: Dict[str, ProjectToken]

  def has_credentials(self, alias: str) -> bool:
    return alias in self.tokens

  def get_credentials(self, alias: str) -> ProjectToken:
    if not self.has_credentials(alias):
      raise KeyError(f"token with alias '{alias}' not found")

    return self.tokens[alias]

  def get_default_credentials(self) -> ProjectToken:
    return self.get_credentials(ALIAS_DEFAULT_TOKEN)


class CredentialsNotFoundError(ValueError):
  """Thrown in case the lookup for a given project failed.

  Attributes:
    message: the error message
    project_name: GCP project name for which the credentials were not found.
  """

  def __init__(
      self,
      message: str,
      project_name: str,
  ) -> None:
    super().__init__(message)
    self.project_name = project_name

  def __str__(self) -> str:
    return f"Credentials for project '{self.project_name}' could not be found!"


def get_env_configuration(env: str) -> ProjectConfiguration:
  """Retrieves the configuration for environment `env`.

  Args:
    env: name of the Intrinsic environment (e.g. 'prod', 'staging', 'dev')

  Raises:
    CredentialsNotFoundError: if configuration could not be found.

  Returns:
    configuration for the environment.
  """
  env_config_file_name = os.path.join(
      userconfig.get_user_config_dir(),
      ENV_STORE_DIRECTORY,
      env + AUTH_CONFIG_EXTENSION,
  )
  try:
    with open(env_config_file_name, "r", encoding="utf-8") as f:
      return parse_config(f, env)
  except FileNotFoundError as e:
    raise CredentialsNotFoundError(
        message="Configuration not found.", project_name=env
    ) from e


def get_project_configuration(project_name: str) -> ProjectConfiguration:
  """Retrieves the configuration for project `project_name` directly from storage.

  Explicitly does not fall back to environment configurations.

  Args:
    project_name: name of the GCP project

  Raises:
    CredentialsNotFoundError: if configuration could not be found.

  Returns:
    configuration for the project.
  """
  project_config_file_name = os.path.join(
      userconfig.get_user_config_dir(),
      STORE_DIRECTORY,
      project_name + AUTH_CONFIG_EXTENSION,
  )
  try:
    with open(project_config_file_name, "r", encoding="utf-8") as f:
      return parse_config(f, project_name)
  except FileNotFoundError as e:
    raise CredentialsNotFoundError(
        message="Configuration not found.", project_name=project_name
    ) from e


def get_configuration(
    name: str, env: Optional[str] = None
) -> ProjectConfiguration:
  """Retrieves the configuration for project `name`.

  It first resolves the environment of the project from `env` or the local
  project-to-environment index (defaulting to 'prod') and tries to get the
  configuration for that environment. If there's no configuration for the
  environment, it falls back to the project configuration.

  Args:
    name: name of the GCP project
    env: optional explicit environment name

  Raises:
    CredentialsNotFoundError: if configuration could not be found.

  Returns:
    configuration for the project or environment.
  """
  env_name = env or lookup_project_env(name)
  if env_name:
    try:
      return get_env_configuration(env_name)
    # TODO: (b/530456416) remove fallback to project
    except CredentialsNotFoundError:
      return get_project_configuration(name)

  # TODO: (b/530456416) remove fallback to project
  try:
    return get_project_configuration(name)
  except CredentialsNotFoundError:
    try:
      return get_env_configuration(ENV_PROD)
    except CredentialsNotFoundError as e:
      raise CredentialsNotFoundError(
          message="Configuration not found.", project_name=name
      ) from e


def get_id_token_credentials(
    project_name: str, env: Optional[str] = None
) -> APIKeyTokenSource:
  """Retrieves default credentials for a project as an ID token source.

  Args:
    project_name: name of the GCP project
    env: optional explicit environment name

  Raises:
    CredentialsNotFoundError: if configuration could not be found.
    ValueError: if `env` is not a recognized environment name.

  Returns:
    APIKeyTokenSource configured for the project's environment portal domain.
  """
  resolved_env = env or lookup_project_env(project_name)
  domain = portal_domain(resolved_env or ENV_PROD)
  config = get_configuration(project_name, env=resolved_env)
  token = config.get_default_credentials()
  return token.as_id_token_credentials(portal_domain=domain)


def parse_config(f: TextIO, name: str) -> ProjectConfiguration:
  config = json.load(f)
  tokens = {
      alias: ProjectToken(
          api_key=token["apiKey"],
          valid_until=(
              datetime.datetime.fromisoformat(token["validUntil"])
              if "validUntil" in token
              else None
          ),
      )
      for alias, token in config["tokens"].items()
  }
  return ProjectConfiguration(name=name, tokens=tokens)


def get_api_key(project: str) -> str:
  """Get the API key from the user's system or from the environment fallback.

  Provides the raw API key explicitly resolving the given GCP project.
  """
  try:
    config = get_configuration(project)
    return config.get_default_credentials().api_key
  except (CredentialsNotFoundError, FileNotFoundError) as e:
    raise ValueError(
        "API key not found in system. Run `inctl auth login` or explicitly"
        " supply one."
    ) from e


@dataclasses.dataclass()
class OrgInfo:
  """Encapsulates the information needed to access an organization."""

  organization: str
  project: str
  environment: Optional[str] = None


class OrgNotFoundError(ValueError):
  """Thrown in case the lookup for a given organization name failed.

  Attributes:
    organization: Organization name for which no information was found.
  """

  def __init__(self, message: str, organization: str) -> None:
    super().__init__(message)
    self.organization = organization

  def __str__(self) -> str:
    return (
        f"Information for organization '{self.organization}' could not be"
        " found!"
    )


def parse_info_from_string(info_string: str) -> OrgInfo:
  """Parses the org and project information from a string.

  Args:
    info_string: String in the format of <org>@<project>

  Raises:
    ValueError: if either org or project can not be extracted from the input.

  Returns:
    The information for the organization.
  """
  org_and_project = info_string.split("@")
  if len(org_and_project) != 2:
    raise ValueError(f"Invalid org or project information: {info_string}")
  org, project = org_and_project
  if not org or not project:
    raise ValueError(f"Invalid org or project information: {info_string}")
  return OrgInfo(organization=org, project=project)


def read_org_info(organization: str) -> OrgInfo:
  """Reads the local org information for the provided organization name.

  Args:
    organization: name of the organization

  Raises:
    OrgNotFoundError: if information for the organization could not be found.

  Returns:
    The information for the organization.
  """
  file_name = os.path.join(
      userconfig.get_user_config_dir(),
      ORG_STORE_DIRECTORY,
      organization + ".json",
  )

  try:
    with open(file_name, "r") as f:
      org_info = json.load(f)
      raw_env = org_info.get("env")
      env = (
          raw_env
          if isinstance(raw_env, str) and raw_env in _PORTAL_DOMAINS
          else None
      )
      return OrgInfo(
          organization=org_info["org"],
          project=org_info["project"],
          environment=env,
      )
  except FileNotFoundError as e:
    raise OrgNotFoundError(message=e.strerror, organization=organization) from e
