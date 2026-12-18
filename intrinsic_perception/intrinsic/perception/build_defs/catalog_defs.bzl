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

"""Starlark provider and rules for aggregating declarative JSON catalogs.

Macros emit a private `catalog_entry` target directly from their inline BUILD
arguments, and each package aggregates those labels with `json_catalog` at
analysis time via `ctx.actions.write`—keeping BUILD files strictly declarative
with no loops, list comprehensions, or duplicated spec tables.
"""

CatalogEntryInfo = provider(
    doc = "Serialized JSON entry emitted alongside a hardware or board target.",
    fields = {
        "category": "Grouping key required when aggregated with grouped = True; optional when ungrouped.",
        "payload": "JSON-encoded object string for this catalog entry.",
    },
)

def _catalog_entry_impl(ctx):
    return [CatalogEntryInfo(
        category = ctx.attr.category,
        payload = ctx.attr.payload,
    )]

catalog_entry = rule(
    implementation = _catalog_entry_impl,
    attrs = {
        "category": attr.string(default = ""),
        "payload": attr.string(mandatory = True),
    },
)

def _json_catalog_impl(ctx):
    out = ctx.outputs.out
    if ctx.attr.grouped:
        grouped = {}
        for dep in ctx.attr.entries:
            info = dep[CatalogEntryInfo]
            category = getattr(info, "category", "")
            if not category:
                fail("Grouped json_catalog entry %s must specify category." % dep.label)
            grouped.setdefault(category, []).append(json.decode(info.payload))
        content = json.encode_indent(grouped, indent = "  ") + "\n"
    else:
        items = [json.decode(dep[CatalogEntryInfo].payload) for dep in ctx.attr.entries]
        content = json.encode_indent(items, indent = "  ") + "\n"
    ctx.actions.write(output = out, content = content)
    return [DefaultInfo(files = depset([out]))]

json_catalog = rule(
    implementation = _json_catalog_impl,
    attrs = {
        "entries": attr.label_list(
            mandatory = True,
            providers = [CatalogEntryInfo],
        ),
        "grouped": attr.bool(default = False),
        "out": attr.output(mandatory = True),
    },
)
