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

from intrinsic.solutions import deployments

solution = deployments.connect(address="localhost:17080")

assert "ai.intrinsic.calculate" in solution.skills.get_skill_ids()

executive = solution.executive
resources = solution.resources
skills = solution.skills.ai.intrinsic

_OPERATIONS = skills.calculate.intrinsic_proto.services.CalculatorOperation
_ADD = _OPERATIONS.CALCULATOR_OPERATION_ADD

cc_calculate1 = skills.calculate(
    calculator=resources.calculator_service, operation=_ADD, x=3, y=5
)
cc_calculate2 = skills.calculate(
    calculator=resources.calculator_service, operation=_ADD, x=2, y=4
)
cc_calculate3 = skills.calculate(
    calculator=resources.calculator_service, operation=_ADD, x=1, y=6
)

executive.run([cc_calculate1, cc_calculate2, cc_calculate3])

assert executive.get_value(cc_calculate1.result).result == 8
assert executive.get_value(cc_calculate2.result).result == 6
assert executive.get_value(cc_calculate3.result).result == 7
