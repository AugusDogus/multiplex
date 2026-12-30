import { Result } from "effect";
import { ArrowDown, ArrowUp, ChevronDown } from "lucide-react";
import { type ReactNode, useEffect, useState } from "react";
import { runResult } from "~/app/run";
import { type BrowseFilter, BrowseQuery, type BrowseType, type BrowseValue } from "~/client/browse";
import { Format } from "~/client/format";
import type { VerifiedServer } from "~/client/discovery";
import type { WebClient } from "~/client/index";
import {
  Menu,
  MenuCheckboxItem,
  MenuItem,
  MenuPopup,
  MenuSeparator,
  MenuSub,
  MenuSubPopup,
  MenuSubTrigger,
  MenuTrigger,
} from "~/components/ui/menu";
import { Spinner } from "~/components/ui/spinner";

const isToggle = (filter: BrowseFilter) => filter.filterType === "boolean";

/** The content type a query shows: the one it names, else the section's first. */
const activeType = (types: readonly BrowseType[], query: BrowseQuery) =>
  types.find((type) => type.id !== undefined && type.id === query.type) ?? types[0];

/** `All ⌄  TV Shows ⌄  ↑ By Title  42 items`: what a library is showing, and in which order. */
export function LibraryControls(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  /** Undefined until the server has named them. */
  readonly types: readonly BrowseType[] | undefined;
  /** What the first type is called, if there are several, until then. */
  readonly firstType: string | undefined;
  readonly query: BrowseQuery;
  readonly total: number | undefined;
  readonly onChange: (next: BrowseQuery) => void;
}) {
  const { query, onChange } = props;
  const types = props.types ?? [];
  const isLoading = props.types === undefined;
  const type = activeType(types, query);
  const [filtersOpen, setFiltersOpen] = useState(false);
  const filters = type?.filters ?? [];
  const toggles = filters.filter(isToggle);
  const lists = filters.filter((filter) => !isToggle(filter));
  const filtered = Object.keys(query.filters).length > 0;
  const sort = BrowseQuery.sortOf(query);
  const Direction = sort.direction === "desc" ? ArrowDown : ArrowUp;
  const sortTitle = type?.sorts.find((option) => option.key === sort.key)?.title ?? "Title";

  return (
    <div className="-ml-2 flex min-h-8 flex-wrap items-center gap-x-1 gap-y-2 text-sm">
      {isLoading || filters.length > 0 ? (
        <Menu open={filtersOpen} onOpenChange={setFiltersOpen}>
          <Trigger label={`Filter: ${filtered ? "Filtered" : "All"}`}>
            {filtered ? "Filtered" : "All"}
            <ChevronDown className="text-muted-foreground size-4" aria-hidden="true" />
          </Trigger>
          <MenuPopup align="start" className="max-h-[60vh]">
            <MenuCheckboxItem
              checked={!filtered}
              onClick={() => onChange(BrowseQuery.cleared(query))}
            >
              All
            </MenuCheckboxItem>
            {isLoading ? (
              <div className="flex justify-center py-2">
                <Spinner className="size-4" aria-label="Loading filters" />
              </div>
            ) : null}
            {toggles.map((filter) => (
              <MenuCheckboxItem
                key={filter.filter}
                checked={query.filters[filter.filter] !== undefined}
                onClick={() => onChange(BrowseQuery.toggled(query, filter.filter, "1"))}
              >
                {filter.title}
              </MenuCheckboxItem>
            ))}
            {lists.length > 0 ? <MenuSeparator /> : null}
            {lists.map((filter) => (
              <FilterValues
                key={filter.filter}
                client={props.client}
                server={props.server}
                filter={filter}
                active={query.filters[filter.filter]}
                wanted={filtersOpen}
                onPick={(value) => onChange(BrowseQuery.toggled(query, filter.filter, value))}
              />
            ))}
          </MenuPopup>
        </Menu>
      ) : null}

      {isLoading && props.firstType !== undefined && query.type === undefined ? (
        // The words beside it would move over once it is known.
        <span className="text-muted-foreground flex items-center gap-1 px-2 py-1 font-medium">
          {props.firstType}
          <ChevronDown className="size-4" aria-hidden="true" />
        </span>
      ) : types.length > 1 && type !== undefined ? (
        <Menu>
          <Trigger label={`Show: ${type.title}`}>
            {type.title}
            <ChevronDown className="text-muted-foreground size-4" aria-hidden="true" />
          </Trigger>
          <MenuPopup align="start">
            {types.map((option) =>
              option.id === undefined ? null : (
                <MenuCheckboxItem
                  key={option.id}
                  checked={option === type}
                  closeOnClick
                  onClick={() => onChange(BrowseQuery.withType(option.id ?? ""))}
                >
                  {option.title}
                </MenuCheckboxItem>
              ),
            )}
          </MenuPopup>
        </Menu>
      ) : null}

      <Menu>
        <Trigger
          label={`Sort by ${sortTitle}, ${sort.direction === "desc" ? "descending" : "ascending"}`}
        >
          <Direction className="text-muted-foreground size-4" aria-hidden="true" />
          By {sortTitle}
        </Trigger>
        <MenuPopup align="start" className="max-h-[60vh]">
          {(type?.sorts ?? []).map((option) => (
            <MenuItem
              key={option.key}
              className="flex items-center justify-between gap-4"
              onClick={() => onChange(BrowseQuery.withSort(query, option))}
            >
              <span>{option.title}</span>
              {option.key === sort.key ? <Direction className="size-4" /> : null}
            </MenuItem>
          ))}
        </MenuPopup>
      </Menu>

      {props.total === undefined || props.total === 0 ? null : (
        <span className="text-muted-foreground ml-1 tabular-nums">
          {Format.itemCount(props.total)}
        </span>
      )}
    </div>
  );
}

function Trigger({ label, children }: { readonly label: string; readonly children: ReactNode }) {
  return (
    <MenuTrigger
      aria-label={label}
      className="hover:bg-accent/60 focus-visible:ring-ring flex cursor-pointer items-center gap-1 rounded-md px-2 py-1 font-medium outline-none focus-visible:ring-2"
    >
      {children}
    </MenuTrigger>
  );
}

type Values =
  | { readonly kind: "Loading" }
  | { readonly kind: "Failed"; readonly text: string }
  | { readonly kind: "Loaded"; readonly values: readonly BrowseValue[] };

function FilterValues(props: {
  readonly client: WebClient;
  readonly server: VerifiedServer;
  readonly filter: BrowseFilter;
  readonly active: string | undefined;
  /** The filter menu is open, so load the values before their submenu is. */
  readonly wanted: boolean;
  readonly onPick: (value: string) => void;
}) {
  const { client, server, filter, wanted } = props;
  const [values, setValues] = useState<Values>({ kind: "Loading" });
  useEffect(() => {
    if (!wanted) return;
    let cancelled = false;
    void runResult(client.filterValues(server, filter)).then((result) => {
      if (cancelled) return;
      setValues(
        Result.isSuccess(result)
          ? { kind: "Loaded", values: result.success }
          : { kind: "Failed", text: result.failure.message },
      );
    });
    return () => {
      cancelled = true;
    };
  }, [client, server, filter, wanted]);

  return (
    <MenuSub>
      <MenuSubTrigger>{filter.title}</MenuSubTrigger>
      <MenuSubPopup className="max-h-[60vh]">
        {values.kind === "Loading" ? (
          <MenuItem disabled aria-label={`Loading ${filter.title}`}>
            <Spinner />
          </MenuItem>
        ) : values.kind === "Failed" ? (
          <MenuItem disabled>{values.text}</MenuItem>
        ) : values.values.length === 0 ? (
          <MenuItem disabled>No options</MenuItem>
        ) : (
          values.values.map((value) => (
            <MenuCheckboxItem
              key={value.key}
              checked={props.active === value.key}
              onClick={() => props.onPick(value.key)}
            >
              {value.title}
            </MenuCheckboxItem>
          ))
        )}
      </MenuSubPopup>
    </MenuSub>
  );
}
