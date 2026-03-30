/* ************************************************************************** */
/*                                                                            */
/*     Copyright (C)         2026 Grisbi Development Team                     */
/*             https://www.grisbi.org/                                         */
/*                                                                            */
/*  This program is free software; you can redistribute it and/or modify      */
/*  it under the terms of the GNU General Public License as published by      */
/*  the Free Software Foundation; either version 2 of the License, or         */
/*  (at your option) any later version.                                       */
/*                                                                            */
/* ************************************************************************** */

#include "config.h"

#include <glib/gi18n.h>

#include "include.h"

/*START_INCLUDE*/
#include "charts_onglet.h"
#include "gsb_data_account.h"
#include "gsb_data_category.h"
#include "gsb_data_budget.h"
#include "gsb_data_payee.h"
#include "gsb_data_transaction.h"
#include "gsb_real.h"
#include "utils_dates.h"
#include "structures.h"
#include "gsb_calendar_entry.h"
/*END_INCLUDE*/

static GtkWidget *charts_root = NULL;

#ifdef HAVE_GOFFICE
#include <goffice/goffice.h>

typedef struct _ChartsKeyValue
{
	gint key;
	gdouble value;
	gchar *label; /* owned */
} ChartsKeyValue;

/* Forward decl for tooltip handler used below */
static gboolean charts_on_query_tooltip (GtkWidget *widget,
										 gint x, gint y,
										 gboolean keyboard_mode,
										 GtkTooltip *tooltip,
										 gpointer user_data);
/* Forward decl for motion handler so we can connect before definition */
static gboolean charts_on_motion (GtkWidget *widget, GdkEventMotion *event, gpointer user_data);
/* Immediate tooltip on hover */
static gboolean charts_on_enter (GtkWidget *widget, GdkEventCrossing *event, gpointer user_data);

/* Ensure text passed to GTK/Pango is valid UTF-8.
 * Returns a newly allocated string. Never returns NULL. */
static gchar *charts_sanitize_label (const gchar *s)
{
	if (!s)
		return g_strdup ("");
	if (g_utf8_validate (s, -1, NULL))
		return g_strdup (s);
#if GLIB_CHECK_VERSION(2,52,0)
	return g_utf8_make_valid (s, -1);
#else
	/* Fallback: best-effort replace invalid bytes with '?' */
	const guchar *p = (const guchar *) s;
	GString *out = g_string_sized_new (strlen (s));
	while (*p)
	{
		if (*p < 0x20 && *p != '\t' && *p != '\n' && *p != '\r') {
			g_string_append_c (out, '?');
			p++;
			continue;
		}
		/* naive: copy byte; not a correct UTF-8 repair but avoids passing invalid control bytes */
		g_string_append_c (out, (char) *p);
		p++;
	}
	return g_string_free (out, FALSE);
#endif
}

/* Enumerations for UI selections */
typedef enum {
	CHARTS_GROUP_PAYEE = 0,
	CHARTS_GROUP_CATEGORY = 1,
	CHARTS_GROUP_ACCOUNT = 2,
	CHARTS_GROUP_BUDGET = 3
} ChartsGroupMode;

typedef enum {
	CHARTS_DATE_RANGE_LAST_MONTH = 0,
	CHARTS_DATE_RANGE_LAST_6_MONTHS = 1,
	CHARTS_DATE_RANGE_LAST_YEAR = 2,
	CHARTS_DATE_RANGE_THIS_YEAR = 3,
	CHARTS_DATE_RANGE_LAST_2_YEARS = 4,
	CHARTS_DATE_RANGE_LAST_5_YEARS = 5,
	CHARTS_DATE_RANGE_ALL_TIME = 6,
	CHARTS_DATE_RANGE_CUSTOM = 7
} ChartsDateRange;

typedef enum {
	CHARTS_GRANULARITY_DAY = 0,
	CHARTS_GRANULARITY_WEEK = 1,
	CHARTS_GRANULARITY_MONTH = 2
} ChartsGranularity;

typedef enum {
	CHARTS_AMOUNT_EXPENSES = 0,
	CHARTS_AMOUNT_INCOMES = 1
} ChartsAmountKind;

typedef enum {
	CHARTS_STYLE_LINES = 0,
	CHARTS_STYLE_STACKED_BARS = 1,
	CHARTS_STYLE_BARS = 2
} ChartsStyle;

/* Controls state */
static gint charts_selected_account = 0; /* 0 = all accounts */
static ChartsGroupMode charts_group_mode = CHARTS_GROUP_PAYEE;
static ChartsDateRange charts_date_range = CHARTS_DATE_RANGE_ALL_TIME;
static ChartsGranularity charts_granularity = CHARTS_GRANULARITY_MONTH;
static ChartsAmountKind charts_amount_kind = CHARTS_AMOUNT_EXPENSES;
static gboolean charts_from_set = FALSE;
static gint charts_from_y = 0, charts_from_m = 0, charts_from_d = 0;
static gboolean charts_to_set = FALSE;
static gint charts_to_y = 0, charts_to_m = 0, charts_to_d = 0;
static ChartsStyle charts_style = CHARTS_STYLE_LINES; /* 0=Lines,1=Stacked bars,2=Bars */

/* Controls widgets */
static GtkWidget *account_combo = NULL;
static GtkWidget *group_combo = NULL;
static GtkWidget *date_combo = NULL;
static GtkWidget *from_entry = NULL;
static GtkWidget *to_entry = NULL;
static GtkWidget *granularity_combo = NULL;
static GtkWidget *type_combo = NULL;
static GArray *account_ids = NULL; /* maps combo index -> account id */

/* Forward declarations for date entry handlers used in G_CALLBACK */
static void charts_on_from_changed (GtkEditable *editable, gpointer user_data);
static void charts_on_to_changed (GtkEditable *editable, gpointer user_data);

static GtkWidget *aggregate_box = NULL;
static GtkWidget *timeseries_box = NULL;
static GtkWidget *income_box = NULL;
static GtkWidget *aggregate_count = NULL;
static GtkWidget *timeseries_count = NULL;
static GtkWidget *income_count = NULL;
/* New toggles and per-group timeseries containers */
static gboolean charts_show_payees = TRUE;
static gboolean charts_show_categories = TRUE;
static gboolean charts_show_budgets = TRUE;
static GtkWidget *chk_payees = NULL;
static GtkWidget *chk_categories = NULL;
static GtkWidget *chk_budgets = NULL;
static GtkWidget *topn_spin = NULL;
static gint charts_topn = 15; /* configurable Top N */
static GtkWidget *pie_payee_box = NULL;
static GtkWidget *pie_category_box = NULL;
static GtkWidget *pie_budget_box = NULL;
/* Vertical guide line overlay for Income vs Payments */
static GtkWidget *income_vline = NULL;
static gint income_mouse_x = -1;
static GtkWidget *ts_payee_box = NULL;
static GtkWidget *ts_category_box = NULL;
static GtkWidget *ts_budget_box = NULL;
static GtkWidget *ts_payee_count = NULL;
static GtkWidget *ts_category_count = NULL;
static GtkWidget *ts_budget_count = NULL;

/* Populate the account combo with "All accounts" + existing accounts, and sync account_ids */
static void charts_populate_accounts (void)
{
	if (!account_combo)
		return;
	/* reset combo and ids */
	if (GTK_IS_COMBO_BOX_TEXT (account_combo))
		gtk_combo_box_text_remove_all (GTK_COMBO_BOX_TEXT (account_combo));
	if (account_ids) { g_array_free (account_ids, TRUE); account_ids = NULL; }
	account_ids = g_array_new (FALSE, FALSE, sizeof (gint));
	gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (account_combo), _("All accounts"));
	{
		gint acc_id = 0;
		g_array_append_val (account_ids, acc_id);
	}
	/* append each account */
	for (GSList *la = gsb_data_account_get_list_accounts (); la; la = la->next)
	{
		gint id = gsb_data_account_get_no_account (la->data);
		gchar *nm = gsb_data_account_get_name (id);
		if (nm)
			gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (account_combo), nm);
		else
			gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (account_combo), _("(unnamed account)"));
		g_array_append_val (account_ids, id);
	}
	gtk_combo_box_set_active (GTK_COMBO_BOX (account_combo), 0);
}
/*
 * charts_clear_box:
 * Destroys all child widgets of the given container @box.
 */
static void charts_clear_box (GtkWidget *box)
{
	GList *children;
	GList *l;

	if (!box || !GTK_IS_CONTAINER (box))
		return;

	children = gtk_container_get_children (GTK_CONTAINER (box));
	for (l = children; l; l = l->next)
	{
		if (l->data && GTK_IS_WIDGET (l->data))
			gtk_widget_destroy (GTK_WIDGET (l->data));
	}
	g_list_free (children);
}

/* Safe property setters: set only if property exists and type matches */
/*
 * charts_set_bool_prop_if:
 * Sets boolean GObject property @name to @v if the property exists and is boolean.
 */
static void charts_set_bool_prop_if (GObject *obj, const gchar *name, gboolean v)
{
	if (!obj || !name) return;
	GParamSpec *pspec = g_object_class_find_property (G_OBJECT_GET_CLASS (obj), name);
	if (pspec && (pspec->value_type == G_TYPE_BOOLEAN))
		g_object_set (obj, name, v, NULL);
}

/*
 * charts_set_double_prop_if:
 * Sets double/float GObject property @name to @v if the property exists and is numeric.
 */
static void charts_set_double_prop_if (GObject *obj, const gchar *name, gdouble v)
{
	if (!obj || !name) return;
	GParamSpec *pspec = g_object_class_find_property (G_OBJECT_GET_CLASS (obj), name);
	if (pspec && (pspec->value_type == G_TYPE_DOUBLE || pspec->value_type == G_TYPE_FLOAT))
		g_object_set (obj, name, v, NULL);
}

/*
 * charts_set_int_prop_if:
 * Sets integer/enum GObject property @name to @v if the property exists and is int/enum.
 */
static void charts_set_int_prop_if (GObject *obj, const gchar *name, gint v)
{
	if (!obj || !name) return;
	GParamSpec *pspec = g_object_class_find_property (G_OBJECT_GET_CLASS (obj), name);
	if (pspec && (pspec->value_type == G_TYPE_INT || pspec->value_type == G_TYPE_ENUM))
		g_object_set (obj, name, v, NULL);
}


/* Placeholder builder no longer needed (using Grisbi calendar entries) */

/*
 * charts_entry_focus_out:
 * Validates and completes a date entry on blur/activate, then delegates to
 * From/To handlers to update filters and refresh.
 *
 * Returns: FALSE to continue normal event processing.
 */
/* Focus-out handler no longer needed (calendar entries validate themselves) */

/*
 * charts_kv_sort_desc:
 * Comparator for sorting ChartsKeyValue pointers by descending value.
 */
static gint charts_kv_sort_desc (gconstpointer a, gconstpointer b)
{
	const ChartsKeyValue *ka = *(ChartsKeyValue* const*) a;
	const ChartsKeyValue *kb = *(ChartsKeyValue* const*) b;
	if (ka->value < kb->value)
		return 1;
	if (ka->value > kb->value)
		return -1;
	return 0;
}

/* Sort ChartsKeyValue by label ascending; keep key==0 ("Other") last */
static gint charts_kv_sort_label_asc_other_last (gconstpointer a, gconstpointer b)
{
	const ChartsKeyValue *ka = *(ChartsKeyValue* const*) a;
	const ChartsKeyValue *kb = *(ChartsKeyValue* const*) b;
	if (ka->key == 0 && kb->key != 0) return 1;
	if (kb->key == 0 && ka->key != 0) return -1;
	const gchar *la = ka->label ? ka->label : "";
	const gchar *lb = kb->label ? kb->label : "";
	/* Use g_strcmp0 for robustness even if strings contain unexpected bytes */
	return g_strcmp0 (la, lb);
}

/*
 * charts_kv_free:
 * Frees owned members of ChartsKeyValue (label). The struct is freed by array if set.
 */
static void charts_kv_free (ChartsKeyValue *kv)
{
	if (!kv)
		return;
	g_free (kv->label);
}

/*
 * charts_set_plot_1d:
 * Creates a single-series plot (e.g., bar/column/pie) under @box from @kvs.
 * Ensures label/value buffers persist for the life of the graph widget.
 */
static void charts_set_plot_1d (GtkWidget *box,
								const gchar *plot_service_id,
								const gchar *title,
								GPtrArray *kvs,
								gint currency_number)
{
	GtkWidget *w;
	GogGraph *graph;
	GogChart *chart;
	GogLabel *gtitle;
	GOData *data;
	GogPlot *plot;
	GogSeries *series;
	GError *error = NULL;

	gint n;
	gchar **labels;
	gdouble *values;
	gint i;

	(void) currency_number; /* reserved for later (formatting tooltips) */

	charts_clear_box (box);

	w = go_graph_widget_new (NULL);
	gtk_box_pack_start (GTK_BOX (box), w, TRUE, TRUE, 0);
	gtk_widget_set_hexpand (w, TRUE);
	gtk_widget_set_vexpand (w, TRUE);
	/* Prevent 0-height allocations in grids/frames. */
	gtk_widget_set_size_request (w, 320, 240);
	gtk_widget_show (w);

	graph = go_graph_widget_get_graph (GO_GRAPH_WIDGET (w));
	chart = go_graph_widget_get_chart (GO_GRAPH_WIDGET (w));

	/* Title */
	if (title && *title)
	{
		gtitle = (GogLabel *) g_object_new (GOG_TYPE_LABEL, NULL);
		data = go_data_scalar_str_new (title, FALSE);
		gog_dataset_set_dim (GOG_DATASET (gtitle), 0, data, NULL);
		gog_object_add_by_name (GOG_OBJECT (graph), "Title", GOG_OBJECT (gtitle));
	}

	plot = (GogPlot *) gog_plot_new_by_name (plot_service_id);
	gog_object_add_by_name (GOG_OBJECT (chart), "Plot", GOG_OBJECT (plot));
	/* Add legend and force single-column layout when supported */
	{
		GogLegend *legend = GOG_LEGEND (g_object_new (GOG_TYPE_LEGEND, NULL));
		/* Try different property names across goffice versions */
		charts_set_int_prop_if (G_OBJECT (legend), "max-cols", 1);
		charts_set_int_prop_if (G_OBJECT (legend), "columns", 1);
		charts_set_int_prop_if (G_OBJECT (legend), "n-cols", 1);
		gog_object_add_by_name (GOG_OBJECT (chart), "Legend", GOG_OBJECT (legend));
	}

	series = GOG_SERIES (gog_plot_new_series (plot));
	/* Grid visibility currently not enforced due to goffice variant differences */

	n = (gint) kvs->len;
	/*
	 * IMPORTANT: go_data_vector_str_new/go_data_vector_val_new do NOT necessarily
	 * copy the provided arrays. They can be dereferenced later during rendering.
	 * So we must keep these arrays alive for as long as the graph widget lives.
	 */
	labels = g_new0 (gchar *, n + 1); /* NULL-terminated for g_strfreev */
	values = g_new0 (gdouble, n);

	/* Pre-compute total for percent labeling when pie */
	gdouble total = 0.0;
	for (i = 0; i < n; i++) {
		ChartsKeyValue *kv = g_ptr_array_index (kvs, i);
		total += kv->value;
	}
	for (i = 0; i < n; i++)
	{
		ChartsKeyValue *kv = g_ptr_array_index (kvs, i);
		const gchar *base = kv->label ? kv->label : _("(unnamed)");
		if (g_strcmp0 (plot_service_id, "GogPiePlot") == 0 && total > 0.0)
		{
			gdouble pct = (kv->value / total) * 100.0;
			gchar buf[256];
			g_snprintf (buf, sizeof buf, "%s (%.1f%%)", base, pct);
			labels[i] = charts_sanitize_label (buf);
		}
		else
		{
			labels[i] = charts_sanitize_label (base);
		}
		values[i] = kv->value;
	}
	labels[n] = NULL;

	/* Attach arrays to widget to extend lifetime; do not auto-free to avoid
	 * ordering issues with GOffice teardown which may still read them. */
	g_object_set_data (G_OBJECT (w), "charts-labels", labels);
	g_object_set_data (G_OBJECT (w), "charts-values", values);

	data = go_data_vector_str_new ((const char * const*) labels, n, NULL);
	gog_series_set_dim (series, 0, data, &error);
	if (error)
	{
		g_error_free (error);
		error = NULL;
	}

	data = go_data_vector_val_new (values, n, NULL);
	gog_series_set_dim (series, 1, data, &error);
	if (error)
	{
		g_error_free (error);
		error = NULL;
	}
}

/* Tooltip handler shared by all graphs.
 * It uses arrays attached on the widget:
 * - "charts-labels" + "charts-values" for 1D
 * - "charts-xlabels" + "charts-ser-%d" + "charts-series-names" for multi
 */
static gboolean charts_on_query_tooltip (GtkWidget *widget,
										 gint x, gint y,
										 gboolean keyboard_mode,
										 GtkTooltip *tooltip,
										 gpointer user_data)
{
	(void) keyboard_mode;
	(void) user_data;
	GtkAllocation alloc;
	gtk_widget_get_allocation (widget, &alloc);
	if (alloc.width <= 0 || alloc.height <= 0)
		return FALSE;
	/* Make tooltip follow the cursor by setting a tiny tip area at pointer */
	GdkRectangle area = { x, y, 2, 2 };
	gtk_tooltip_set_tip_area (tooltip, &area);

	/* 1D case */
	gchar **labels = g_object_get_data (G_OBJECT (widget), "charts-labels");
	gdouble *values = g_object_get_data (G_OBJECT (widget), "charts-values");
	if (labels && values)
	{
		gint n = 0;
		while (labels[n] != NULL) n++;
		if (n <= 0) return FALSE;
		/* compute total for percentages */
		gdouble total = 0.0;
		for (gint i = 0; i < n; i++) total += values[i];
		gint idx = (gint) ((gdouble) x / (gdouble) alloc.width * (gdouble) n);
		if (idx < 0) idx = 0;
		if (idx >= n) idx = n - 1;
		const gchar *xl = labels[idx] ? labels[idx] : "";
		gdouble v = values[idx];
		gchar buf[256];
		if (total > 0.0)
		{
			gdouble pct = (v / total) * 100.0;
			g_snprintf (buf, sizeof buf, "%s: %.1f%%", xl, pct);
		}
		else
		{
			g_snprintf (buf, sizeof buf, "%s: %.2f", xl, v);
		}
		gtk_tooltip_set_text (tooltip, buf);
		return TRUE;
	}

	/* Multi-series case */
	gchar **xlabels = g_object_get_data (G_OBJECT (widget), "charts-xlabels");
	if (xlabels)
	{
		gint n = 0;
		while (xlabels[n] != NULL) n++;
		if (n <= 0) return FALSE;
		gint idx = (gint) ((gdouble) x / (gdouble) alloc.width * (gdouble) n);
		if (idx < 0) idx = 0;
		if (idx >= n) idx = n - 1;

		/* Count series */
		gint s = 0;
		for (;; s++)
		{
			gchar key[32];
			g_snprintf (key, sizeof key, "charts-ser-%d", s);
			gpointer arr = g_object_get_data (G_OBJECT (widget), key);
			if (!arr) break;
		}
		if (s <= 0) return FALSE;

		gchar **series_names = g_object_get_data (G_OBJECT (widget), "charts-series-names");
		/* If exactly 2 series (Income/Payments), show both values at this x */
		if (s == 2)
		{
			gdouble *vals0 = g_object_get_data (G_OBJECT (widget), "charts-ser-0");
			gdouble *vals1 = g_object_get_data (G_OBJECT (widget), "charts-ser-1");
			const gchar *n0 = (series_names && series_names[0]) ? series_names[0] : _("Series 1");
			const gchar *n1 = (series_names && series_names[1]) ? series_names[1] : _("Series 2");
			const gchar *xl = xlabels[idx] ? xlabels[idx] : "";
			gchar buf[256];
			g_snprintf (buf, sizeof buf, "%s\n%s: %.2f\n%s: %.2f", xl,
			            n0, vals0 ? vals0[idx] : 0.0,
			            n1, vals1 ? vals1[idx] : 0.0);
			gtk_tooltip_set_text (tooltip, buf);
			return TRUE;
		}
		/* Choose a single series heuristically for stacked/grouped cases:
		 * - Try stacked-like selection based on relative y position
		 * - Fallback: pick series with max value at this x
		 */
		gdouble mouse_ratio = 1.0 - ((gdouble) y / (gdouble) alloc.height);
		if (mouse_ratio < 0.0) mouse_ratio = 0.0;
		if (mouse_ratio > 1.0) mouse_ratio = 1.0;

		gdouble total = 0.0;
		for (gint i = 0; i < s; i++)
		{
			gchar key[32];
			g_snprintf (key, sizeof key, "charts-ser-%d", i);
			gdouble *vals = g_object_get_data (G_OBJECT (widget), key);
			if (!vals) continue;
			total += vals[idx];
		}
		gint chosen = -1;
		if (total > 0.0)
		{
			gdouble acc = 0.0;
			for (gint i = 0; i < s; i++)
			{
				gchar key[32];
				g_snprintf (key, sizeof key, "charts-ser-%d", i);
				gdouble *vals = g_object_get_data (G_OBJECT (widget), key);
				if (!vals) continue;
				gdouble next = acc + vals[idx];
				if (mouse_ratio * total <= next) { chosen = i; break; }
				acc = next;
			}
		}
		if (chosen < 0)
		{
			/* fallback: max value at idx */
			gdouble best = -G_MAXDOUBLE;
			for (gint i = 0; i < s; i++)
			{
				gchar key[32];
				g_snprintf (key, sizeof key, "charts-ser-%d", i);
				gdouble *vals = g_object_get_data (G_OBJECT (widget), key);
				if (!vals) continue;
				if (vals[idx] > best) { best = vals[idx]; chosen = i; }
			}
		}
		if (chosen < 0) return FALSE;
		gchar key[32];
		g_snprintf (key, sizeof key, "charts-ser-%d", chosen);
		gdouble *vals = g_object_get_data (G_OBJECT (widget), key);
		const gchar *sname = (series_names && series_names[chosen]) ? series_names[chosen] : "";
		const gchar *xl = xlabels[idx] ? xlabels[idx] : "";
		gchar buf[256];
		g_snprintf (buf, sizeof buf, "%s — %s: %.2f", sname, xl, vals ? vals[idx] : 0.0);
		gtk_tooltip_set_text (tooltip, buf);
		return TRUE;
	}

	return FALSE;
}

/* On mouse motion, retrigger tooltip query so it follows the cursor */
static gboolean charts_on_motion (GtkWidget *widget, GdkEventMotion *event, gpointer user_data)
{
	(void) user_data;
	/* Update income vline if present for this chart container */
	GtkWidget *node = widget;
	for (int depth = 0; depth < 3 && node; depth++)
	{
		GtkWidget *v = g_object_get_data (G_OBJECT (node), "vline-darea");
		if (v)
		{
			income_mouse_x = (gint) event->x;
			gtk_widget_queue_draw (v);
			break;
		}
		node = gtk_widget_get_parent (node);
	}
	gtk_widget_trigger_tooltip_query (widget);
	return FALSE;
}

/* Show tooltip instantly when pointer enters the chart widget */
static gboolean charts_on_enter (GtkWidget *widget, GdkEventCrossing *event, gpointer user_data)
{
	(void) user_data;
	/* Prime the highlight position on enter and redraw */
	GtkWidget *node = widget;
	for (int depth = 0; depth < 3 && node; depth++)
	{
		GtkWidget *v = g_object_get_data (G_OBJECT (node), "vline-darea");
		if (v)
		{
			income_mouse_x = (gint) event->x;
			gtk_widget_queue_draw (v);
			break;
		}
		node = gtk_widget_get_parent (node);
	}
	gtk_widget_trigger_tooltip_query (widget);
	return FALSE;
}

/*
 * charts_build_topn:
 * @accum: a GHashTable mapping GINT_TO_POINTER(key) -> gdouble* amount (owned by @accum)
 * @top_n: maximum number of leading groups to keep before merging the rest
 * @other_label: label to use for the aggregated "other" bucket (nullable)
 * @make_label: callback to turn a key (gint) into a newly allocated label (nullable)
 *
 * Builds a new GPtrArray of ChartsKeyValue entries from an accumulation hash table.
 * The entries are sorted by descending value; the first @top_n are copied as-is
 * (labels are duplicated using @make_label when provided). The remaining entries'
 * values are summed together into a single trailing "Other" entry if the sum is > 0.
 *
 * Ownership and lifetime:
 * - Returns: GPtrArray* whose elements (ChartsKeyValue*) each own their label.
 * - The caller owns the returned array and must free it with g_ptr_array_free(array, TRUE).
 * - The input @accum remains unchanged and retains ownership of its stored gdouble* values.
 */
static GPtrArray *charts_build_topn (GHashTable *accum,
									 gint top_n,
									 const gchar *other_label,
									 gchar *(*make_label)(gint key))
{
	GPtrArray *all;
	GPtrArray *out;
	GHashTableIter iter;
	gpointer k;
	gpointer v;
	gdouble other_sum = 0.0;
	gint i;

	all = g_ptr_array_new_with_free_func ((GDestroyNotify) charts_kv_free);
	g_hash_table_iter_init (&iter, accum);
	while (g_hash_table_iter_next (&iter, &k, &v))
	{
		ChartsKeyValue *kv;
		kv = g_new0 (ChartsKeyValue, 1);
		kv->key = GPOINTER_TO_INT (k);
		kv->value = *(gdouble *) v;
		kv->label = make_label ? make_label (kv->key) : NULL;
		g_ptr_array_add (all, kv);
	}

	g_ptr_array_sort (all, charts_kv_sort_desc);

	out = g_ptr_array_new_with_free_func ((GDestroyNotify) charts_kv_free);
	for (i = 0; i < (gint) all->len; i++)
	{
		ChartsKeyValue *kv = g_ptr_array_index (all, i);
		if (i < top_n)
		{
			ChartsKeyValue *copy = g_new0 (ChartsKeyValue, 1);
			copy->key = kv->key;
			copy->value = kv->value;
			copy->label = kv->label ? g_strdup (kv->label) : NULL;
			g_ptr_array_add (out, copy);
		}
		else
		{
			other_sum += kv->value;
		}
	}

	if (other_sum > 0.0)
	{
		ChartsKeyValue *other = g_new0 (ChartsKeyValue, 1);
		other->key = 0;
		other->value = other_sum;
		other->label = g_strdup (other_label ? other_label : _("Other"));
		g_ptr_array_add (out, other);
	}

	g_ptr_array_free (all, TRUE);
	return out;
}

/* Returns a newly allocated display label for a payee number. */
static gchar *charts_label_payee (gint payee_number)
{
	const gchar *name = gsb_data_payee_get_name (payee_number, FALSE);
	return charts_sanitize_label (name ? name : _("No payee defined"));
}

/* Returns a newly allocated display label for a category number. */
static gchar *charts_label_category (gint category_number)
{
	/* This one returns an allocated string */
	gchar *name = gsb_data_category_get_name (category_number, 0, _("No category defined"));
	if (!name)
		return charts_sanitize_label (_("No category defined"));
	if (g_utf8_validate (name, -1, NULL))
		return name;
	gchar *fixed = charts_sanitize_label (name);
	g_free (name);
	return fixed;
}

/* Returns a newly allocated display label for an account number. */
static gchar *charts_label_account (gint account_number)
{
	const gchar *name = gsb_data_account_get_name (account_number);
	return charts_sanitize_label (name ? name : _("No account defined"));
}

/* Returns a newly allocated display label for a budgetary line composite key. */
static gchar *charts_label_budgetary_line (gint composite_key)
{
	gint div = (composite_key >> 16) & 0xFFFF;
	gint sub = composite_key & 0xFFFF;
	gchar *nm = gsb_data_budget_get_name (div, sub, _("No budgetary line defined"));
	if (!nm)
		return charts_sanitize_label (_("No budgetary line defined"));
	if (g_utf8_validate (nm, -1, NULL))
		return nm;
	gchar *fixed = charts_sanitize_label (nm);
	g_free (nm);
	return fixed;
}

/* Adds val to accumulator table entry keyed by @key, creating it when missing. */
static void charts_accum_add (GHashTable *accum, gint key, gdouble val)
{
	gdouble *p;
	p = g_hash_table_lookup (accum, GINT_TO_POINTER (key));
	if (!p)
	{
		p = g_new0 (gdouble, 1);
		g_hash_table_insert (accum, GINT_TO_POINTER (key), p);
	}
	*p += val;
}

typedef struct _ChartsDateWindow {
	gint start_year;
	gint start_month; /* 1..12 */
	gint start_day;   /* 1..31 */
	gint end_year;
	gint end_month;   /* 1..12 */
	gint end_day;     /* 1..31 */
	gboolean enabled;
} ChartsDateWindow;

/* charts_date_range values:
 * 0=Last month, 1=Last 6 months, 2=Last year, 3=This year, 4=Last 2 years, 5=Last 5 years, 6=All time
 */
/*
 * charts_compute_date_window:
 * Produces the active inclusive date window from presets or explicit From/To.
 * For "All time", the window is disabled (enabled=FALSE).
 */
static ChartsDateWindow charts_compute_date_window (void)
{
	ChartsDateWindow w = {0};
	time_t now_t = time (NULL);
	struct tm now_tm;
	localtime_r (&now_t, &now_tm);
	gint cy = now_tm.tm_year + 1900;
	gint cm = now_tm.tm_mon + 1;

	/* Explicit From/To override presets only if BOTH are set and valid */
	if (charts_from_set && charts_to_set &&
	    g_date_valid_dmy (charts_from_d, charts_from_m, charts_from_y) &&
	    g_date_valid_dmy (charts_to_d, charts_to_m, charts_to_y))
	{
		w.enabled = TRUE;
		if (charts_from_set) { w.start_year = charts_from_y; w.start_month = charts_from_m; w.start_day = charts_from_d; }
		else { w.start_year = 1900; w.start_month = 1; w.start_day = 1; }
		if (charts_to_set) { w.end_year = charts_to_y; w.end_month = charts_to_m; w.end_day = charts_to_d; }
		else { w.end_year = 9999; w.end_month = 12; w.end_day = 31; }
		return w;
	}

	if (charts_date_range == CHARTS_DATE_RANGE_ALL_TIME) { w.enabled = FALSE; return w; }
	w.enabled = TRUE;

	switch (charts_date_range)
	{
		case CHARTS_DATE_RANGE_LAST_MONTH:
		{
			gint m = cm - 1;
			gint y = cy;
			if (m == 0) { m = 12; y--; }
			w.start_year = y; w.start_month = m; w.start_day = 1;
			/* end day = last day of month */
			GDate *gd = g_date_new_dmy (1, m, y);
			g_date_add_months (gd, 1);
			g_date_subtract_days (gd, 1);
			w.end_year = g_date_get_year (gd);
			w.end_month = g_date_get_month (gd);
			w.end_day = g_date_get_day (gd);
			g_date_free (gd);
		} break;
		case CHARTS_DATE_RANGE_LAST_6_MONTHS:
		{
			gint total = cy * 12 + (cm - 1);
			gint start_total = total - 5;
			w.start_year = start_total / 12;
			w.start_month = (start_total % 12) + 1;
			w.start_day = 1;
			w.end_year = cy; w.end_month = cm; w.end_day = 31;
		} break;
		case CHARTS_DATE_RANGE_LAST_YEAR:
		{
			gint total = cy * 12 + (cm - 1);
			gint start_total = total - 11;
			w.start_year = start_total / 12;
			w.start_month = (start_total % 12) + 1;
			w.start_day = 1;
			w.end_year = cy; w.end_month = cm; w.end_day = 31;
		} break;
		case CHARTS_DATE_RANGE_THIS_YEAR:
		{
			w.start_year = cy; w.start_month = 1; w.start_day = 1;
			w.end_year = cy; w.end_month = 12; w.end_day = 31;
		} break;
		case CHARTS_DATE_RANGE_LAST_2_YEARS:
		{
			gint total = cy * 12 + (cm - 1);
			gint start_total = total - 23;
			w.start_year = start_total / 12;
			w.start_month = (start_total % 12) + 1;
			w.start_day = 1;
			w.end_year = cy; w.end_month = cm; w.end_day = 31;
		} break;
		case CHARTS_DATE_RANGE_LAST_5_YEARS:
		{
			gint total = cy * 12 + (cm - 1);
			gint start_total = total - 59;
			w.start_year = start_total / 12;
			w.start_month = (start_total % 12) + 1;
			w.start_day = 1;
			w.end_year = cy; w.end_month = cm; w.end_day = 31;
		} break;
		default:
			w.enabled = FALSE;
	}
	return w;
}

/*
 * charts_date_in_window:
 * Tests whether @gd lies within inclusive @w; returns TRUE when @w is disabled.
 */
static gboolean charts_date_in_window (const GDate *gd, const ChartsDateWindow *w)
{
	if (!w->enabled || !gd) return TRUE;
	gint y = g_date_get_year ((GDate*) gd);
	gint m = g_date_get_month ((GDate*) gd);
	gint d = g_date_get_day ((GDate*) gd);
	if (y < w->start_year) return FALSE;
	if (y == w->start_year)
	{
		if (m < w->start_month) return FALSE;
		if (m == w->start_month && d < w->start_day) return FALSE;
	}
	if (y > w->end_year) return FALSE;
	if (y == w->end_year)
	{
		if (m > w->end_month) return FALSE;
		if (m == w->end_month && d > w->end_day) return FALSE;
	}
	return TRUE;
}

/* When using Custom range, refresh only when both dates are set and valid and From <= To */
static void charts_maybe_refresh_dates (void)
{
	if (charts_date_range != CHARTS_DATE_RANGE_CUSTOM)
	{
		charts_onglet_refresh_from_notebook ();
		return;
	}
	if (!charts_from_set || !charts_to_set)
		return;
	if (!g_date_valid_dmy (charts_from_d, charts_from_m, charts_from_y))
		return;
	if (!g_date_valid_dmy (charts_to_d, charts_to_m, charts_to_y))
		return;
	/* ensure from <= to */
	gint from_total = charts_from_y * 10000 + charts_from_m * 100 + charts_from_d;
	gint to_total = charts_to_y * 10000 + charts_to_m * 100 + charts_to_d;
	if (from_total > to_total)
		return;
	charts_onglet_refresh_from_notebook ();
}
typedef struct _ChartsMonthSpan {
	gint start_year;
	gint start_month; /* 1..12 */
	gint end_year;
	gint end_month;   /* 1..12 */
	gint count;       /* inclusive months */
} ChartsMonthSpan;

/*
 * charts_compute_month_span:
 * Computes month span covering either the explicit window or the min/max
 * months observed in transactions (filtered by @account_filter when >0).
 */
static ChartsMonthSpan charts_compute_month_span (gint account_filter, const ChartsDateWindow *win)
{
	ChartsMonthSpan s = {0};
	gboolean have = FALSE;
	gint min_total = G_MAXINT;
	gint max_total = G_MININT;

	if (win->enabled)
	{
		min_total = win->start_year * 12 + (win->start_month - 1);
		max_total = win->end_year * 12 + (win->end_month - 1);
		have = TRUE;
	}
	else
	{
		GSList *it;
		for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
		{
			gpointer tr_ptr = it->data;
			gint trn = gsb_data_transaction_get_transaction_number (tr_ptr);
			if (account_filter > 0 &&
				gsb_data_transaction_get_account_number (trn) != account_filter)
				continue;
			const GDate *gd = gsb_data_transaction_get_date (trn);
			if (!gd) continue;
			gint y = g_date_get_year ((GDate*) gd);
			gint m = g_date_get_month ((GDate*) gd);
			gint t = y * 12 + (m - 1);
			if (t < min_total) min_total = t;
			if (t > max_total) max_total = t;
			have = TRUE;
		}
	}

	if (!have || max_total < min_total)
	{
		/* fallback to current month single point */
		time_t now_t = time (NULL);
		struct tm now_tm;
		localtime_r (&now_t, &now_tm);
		min_total = max_total = (now_tm.tm_year + 1900) * 12 + now_tm.tm_mon;
	}

	s.start_year = min_total / 12;
	s.start_month = (min_total % 12) + 1;
	s.end_year = max_total / 12;
	s.end_month = (max_total % 12) + 1;
	s.count = (max_total - min_total) + 1;
	return s;
}

/*
 * charts_set_plot_multi:
 * Creates a multi-series plot sharing X labels. If @force_stacked is TRUE and
 * the plot is a column/bar plot, stacking is enabled when supported.
 * Keeps arrays alive by attaching them to the graph widget's object data.
 */
static void charts_set_plot_multi (GtkWidget *box,
								   const gchar *plot_service_id,
								   const gchar *title,
								   gchar **x_labels, /* NULL-terminated */
								   GPtrArray *series_values, /* array of gdouble* each sized n */
								   gchar **series_names, /* NULL-terminated names array */
								   gint n,
								   gboolean force_stacked)
{
	GtkWidget *w;
	GogGraph *graph;
	GogChart *chart;
	GogLabel *gtitle;
	GOData *data;
	GError *error = NULL;
	gint i;

	charts_clear_box (box);

	w = go_graph_widget_new (NULL);
	gtk_box_pack_start (GTK_BOX (box), w, TRUE, TRUE, 0);
	gtk_widget_set_hexpand (w, TRUE);
	gtk_widget_set_vexpand (w, TRUE);
	gtk_widget_set_size_request (w, 320, 240);
	gtk_widget_show (w);

	graph = go_graph_widget_get_graph (GO_GRAPH_WIDGET (w));
	chart = go_graph_widget_get_chart (GO_GRAPH_WIDGET (w));

	if (title && *title)
	{
		gtitle = (GogLabel *) g_object_new (GOG_TYPE_LABEL, NULL);
		data = go_data_scalar_str_new (title, FALSE);
		gog_dataset_set_dim (GOG_DATASET (gtitle), 0, data, NULL);
		gog_object_add_by_name (GOG_OBJECT (graph), "Title", GOG_OBJECT (gtitle));
	}

	/* Add legend and force single-column layout when supported */
	{
		GogLegend *legend = GOG_LEGEND (g_object_new (GOG_TYPE_LEGEND, NULL));
		charts_set_int_prop_if (G_OBJECT (legend), "max-cols", 1);
		charts_set_int_prop_if (G_OBJECT (legend), "columns", 1);
		charts_set_int_prop_if (G_OBJECT (legend), "n-cols", 1);
		gog_object_add_by_name (GOG_OBJECT (chart), "Legend", GOG_OBJECT (legend));
	}

	/* Create a single plot and attach all series to it */
	GogPlot *plot = (GogPlot *) gog_plot_new_by_name (plot_service_id);
	gog_object_add_by_name (GOG_OBJECT (chart), "Plot", GOG_OBJECT (plot));
	/* If stacked bars requested and plot is a bar/column plot, try to enable stacking */
	if (g_strcmp0 (plot_service_id, "GogBarColPlot") == 0 && force_stacked)
	{
		/* property names may vary; set only if present */
		charts_set_bool_prop_if (G_OBJECT (plot), "stacked", TRUE);
		/* Some goffice versions use 'grouping' enum: 0=clustered, 1=stacked, 2=percent_stacked */
		charts_set_int_prop_if (G_OBJECT (plot), "grouping", 1);
		/* Nicer stacked look: small gaps, no overlap */
		charts_set_double_prop_if (G_OBJECT (plot), "gap-percentage", 0.15);
		charts_set_double_prop_if (G_OBJECT (plot), "overlap-percentage", 0.0);
		charts_set_double_prop_if (G_OBJECT (plot), "group-overlap", 0.0);
		charts_set_double_prop_if (G_OBJECT (plot), "bars-overlap", 0.0);
		/* Ensure vertical columns (not horizontal bars) if property exists */
		charts_set_bool_prop_if (G_OBJECT (plot), "horizontal", FALSE);
	}

	for (i = 0; series_values && i < (gint) series_values->len; i++)
	{
		GogSeries *series;
		gdouble *vals = g_ptr_array_index (series_values, i);

		series = GOG_SERIES (gog_plot_new_series (plot));

		/* Create a dedicated X labels GOData per series to avoid reattachment issues */
		GOData *x = go_data_vector_str_new ((const char * const*) x_labels, n, NULL);
		gog_series_set_dim (series, 0, x, &error);
		if (error)
		{
			g_error_free (error);
			error = NULL;
		}

		GOData *y = go_data_vector_val_new (vals, n, NULL);
		gog_series_set_dim (series, 1, y, &error);
		if (error)
		{
			g_error_free (error);
			error = NULL;
		}

		if (series_names && series_names[i])
		{
			GOData *name_src = go_data_scalar_str_new (series_names[i], FALSE);
			gog_series_set_name (series, GO_DATA_SCALAR (name_src), NULL);
		}
	}

	/* Keep arrays alive; avoid auto-free to prevent lifetime races during widget destroy */
	g_object_set_data (G_OBJECT (w), "charts-xlabels", x_labels);
	for (i = 0; series_values && i < (gint) series_values->len; i++)
	{
		gchar key[32];
		g_snprintf (key, sizeof key, "charts-ser-%d", i);
		g_object_set_data (G_OBJECT (w), key, g_ptr_array_index (series_values, i));
	}
	if (series_names)
		g_object_set_data (G_OBJECT (w), "charts-series-names", series_names);

	/* Enable per-chart tooltips */
	gtk_widget_set_has_tooltip (w, TRUE);
	g_signal_connect (w, "query-tooltip", G_CALLBACK (charts_on_query_tooltip), NULL);
	/* Track mouse motion to update tooltip position */
	g_signal_connect (w, "motion-notify-event", G_CALLBACK (charts_on_motion), NULL);
	g_signal_connect (w, "enter-notify-event", G_CALLBACK (charts_on_enter), NULL);
}

/* -------- Refresh helpers (split from charts_refresh) -------- */

/* Helper to create one timeseries section (chart box + count label) and add it to a row */
static void charts_add_timeseries_section (GtkWidget **out_box, GtkWidget **out_count, GtkWidget *row)
{
	GtkWidget *v;
	if (!out_box || !out_count || !row)
		return;
	v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
	*out_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_pack_start (GTK_BOX (v), *out_box, TRUE, TRUE, 0);
	*out_count = gtk_label_new ("");
	gtk_label_set_use_markup (GTK_LABEL (*out_count), TRUE);
	gtk_widget_set_halign (*out_count, GTK_ALIGN_START);
	gtk_box_pack_start (GTK_BOX (v), *out_count, FALSE, FALSE, 0);
	gtk_box_pack_start (GTK_BOX (row), v, TRUE, TRUE, 0);
	gtk_widget_set_hexpand (v, TRUE);
	gtk_widget_set_vexpand (v, TRUE);
	gtk_widget_set_hexpand (*out_box, TRUE);
	gtk_widget_set_vexpand (*out_box, TRUE);
	gtk_widget_show (*out_box);
	gtk_widget_show (v);
}

/* Draw handler for income vline overlay */
static gboolean charts_on_income_draw (GtkWidget *widget, cairo_t *cr, gpointer user_data)
{
	(void) user_data;
	GtkAllocation alloc;
	gtk_widget_get_allocation (widget, &alloc);
	if (income_mouse_x < 0 || income_mouse_x >= alloc.width)
		return FALSE;
	/* Determine bucket width from number of X labels attached to the graph widget */
	gint buckets = 0;
	{
		/* widget (drawing area) -> overlay; overlay -> income_box (main child) */
		GtkWidget *overlay = gtk_widget_get_parent (widget);
		GList *overlay_children = overlay ? gtk_container_get_children (GTK_CONTAINER (overlay)) : NULL;
		if (overlay_children)
		{
			GtkWidget *income_box_local = GTK_WIDGET (overlay_children->data);
			GList *box_children = gtk_container_get_children (GTK_CONTAINER (income_box_local));
			if (box_children)
			{
				GtkWidget *graph_w = GTK_WIDGET (box_children->data);
				gchar **xlabels = g_object_get_data (G_OBJECT (graph_w), "charts-xlabels");
				if (xlabels)
				{
					while (xlabels[buckets] != NULL) buckets++;
				}
				g_list_free (box_children);
			}
			g_list_free (overlay_children);
		}
	}
	if (buckets <= 0)
		return FALSE;

	/* Compute highlighted bucket index and draw a semi-transparent rectangle */
	gint idx = (gint) ((gdouble) income_mouse_x / (gdouble) alloc.width * (gdouble) buckets);
	if (idx < 0) idx = 0;
	if (idx >= buckets) idx = buckets - 1;
	gdouble x0 = floor ((gdouble) idx * (gdouble) alloc.width / (gdouble) buckets);
	gdouble x1 = floor ((gdouble) (idx + 1) * (gdouble) alloc.width / (gdouble) buckets);
	cairo_save (cr);
	cairo_set_source_rgba (cr, 0.1, 0.4, 0.8, 0.15);
	cairo_rectangle (cr, x0, 0, x1 - x0, alloc.height);
	cairo_fill (cr);
	cairo_restore (cr);
	return FALSE;
}
/* Collect per-group sums and count matching transactions according to filters */
static void charts_collect_group_sums (GHashTable *by_group,
									   const ChartsDateWindow *win,
									   gint *out_count)
{
	GSList *it;
	gint count = 0;
	for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
	{
		gint tr;
		gpointer tr_ptr = it->data;
		GsbReal r;
		gdouble v;

		tr = gsb_data_transaction_get_transaction_number (tr_ptr);
		/* account filter */
		if (charts_selected_account > 0 &&
			gsb_data_transaction_get_account_number (tr) != charts_selected_account)
			continue;
		if (!charts_date_in_window (gsb_data_transaction_get_date (tr), win))
			continue;

		r = gsb_data_transaction_get_amount (tr);
		v = gsb_real_real_to_double (r);
		/* type filter */
		if (charts_amount_kind == CHARTS_AMOUNT_EXPENSES && v >= 0.0) continue; /* Expenses: keep debits */
		if (charts_amount_kind == CHARTS_AMOUNT_INCOMES && v < 0.0) continue;  /* Incomes: keep credits */
		count++;
		if (v < 0.0) v = -v; /* always use abs magnitude */

		gint gkey = 0;
		if (charts_group_mode == CHARTS_GROUP_PAYEE)
			gkey = gsb_data_transaction_get_payee_number (tr);
		else if (charts_group_mode == CHARTS_GROUP_CATEGORY)
			gkey = gsb_data_transaction_get_category_number (tr);
		else if (charts_group_mode == CHARTS_GROUP_ACCOUNT)
			gkey = gsb_data_transaction_get_account_number (tr);
		else /* Budgetary line: composite key div<<16 | sub */
		{
			gint div = gsb_data_transaction_get_budgetary_number (tr);
			gint sub = gsb_data_transaction_get_sub_budgetary_number (tr);
			gkey = ((div & 0xFFFF) << 16) | (sub & 0xFFFF);
		}
		charts_accum_add (by_group, gkey, v);
	}
	if (out_count) *out_count = count;
}

/* Render the "Grouped amounts" chart and update its count label */
static void charts_render_grouped_amounts (const ChartsDateWindow *win)
{
	/* Three pie charts: payee, category, budgetary lines */
	GHashTable *acc_payee = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
	GHashTable *acc_categ = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
	GHashTable *acc_budget = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
	gint count = 0;

	for (GSList *it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
	{
		gint trn = gsb_data_transaction_get_transaction_number (it->data);
		if (charts_selected_account > 0 &&
			gsb_data_transaction_get_account_number (trn) != charts_selected_account)
			continue;
		if (!charts_date_in_window (gsb_data_transaction_get_date (trn), win))
			continue;
		GsbReal r = gsb_data_transaction_get_amount (trn);
		gdouble v = gsb_real_real_to_double (r);
		if (charts_amount_kind == CHARTS_AMOUNT_EXPENSES && v >= 0.0) continue;
		if (charts_amount_kind == CHARTS_AMOUNT_INCOMES && v < 0.0) continue;
		if (v < 0.0) v = -v;
		count++;
		charts_accum_add (acc_payee, gsb_data_transaction_get_payee_number (trn), v);
		charts_accum_add (acc_categ, gsb_data_transaction_get_category_number (trn), v);
		gint div = gsb_data_transaction_get_budgetary_number (trn);
		gint sub = gsb_data_transaction_get_sub_budgetary_number (trn);
		gint key = ((div & 0xFFFF) << 16) | (sub & 0xFFFF);
		charts_accum_add (acc_budget, key, v);
	}

	/* Label makers */
	gchar *make_budget_label_key (gint k)
	{
		gint div = (k >> 16) & 0xFFFF;
		gint sub = k & 0xFFFF;
		gchar *nm = gsb_data_budget_get_name (div, sub, _("No budgetary line defined"));
		return nm ? nm : charts_sanitize_label (_("No budgetary line defined"));
	}

	/* Payees pie */
	if (pie_payee_box)
		gtk_widget_set_visible (pie_payee_box, charts_show_payees);
	if (charts_show_payees)
	{
		GPtrArray *payees = charts_build_topn (acc_payee, charts_topn, _("Other"), charts_label_payee);
		g_ptr_array_sort (payees, charts_kv_sort_label_asc_other_last);
		charts_set_plot_1d (pie_payee_box, "GogPiePlot", _("By payee"), payees, 0);
		g_ptr_array_free (payees, TRUE);
	}

	/* Categories pie */
	if (pie_category_box)
		gtk_widget_set_visible (pie_category_box, charts_show_categories);
	if (charts_show_categories)
	{
		GPtrArray *categs = charts_build_topn (acc_categ, charts_topn, _("Other"), charts_label_category);
		g_ptr_array_sort (categs, charts_kv_sort_label_asc_other_last);
		charts_set_plot_1d (pie_category_box, "GogPiePlot", _("By category"), categs, 0);
		g_ptr_array_free (categs, TRUE);
	}

	/* Budgets pie */
	if (pie_budget_box)
		gtk_widget_set_visible (pie_budget_box, charts_show_budgets);
	if (charts_show_budgets)
	{
		GPtrArray *budgets = charts_build_topn (acc_budget, charts_topn, _("Other"), make_budget_label_key);
		g_ptr_array_sort (budgets, charts_kv_sort_label_asc_other_last);
		charts_set_plot_1d (pie_budget_box, "GogPiePlot", _("By budgetary line"), budgets, 0);
		g_ptr_array_free (budgets, TRUE);
	}

	if (aggregate_count)
	{
		gchar buf[128];
		g_snprintf (buf, sizeof buf, _("<small>Transactions: %d</small>"), count);
		gtk_label_set_markup (GTK_LABEL (aggregate_count), buf);
	}

	g_hash_table_destroy (acc_payee);
	g_hash_table_destroy (acc_categ);
	g_hash_table_destroy (acc_budget);
}

/* Render the "Income vs Payments" timeseries and update its count label */
static void charts_render_income_vs_payments (const ChartsDateWindow *win)
{
	GSList *it;
	gint count_for_income = 0;
	ChartsMonthSpan span = charts_compute_month_span (charts_selected_account, win);
	/* Guard against invalid month/year coming from window/span */
	{
		time_t now_t = time (NULL);
		struct tm now_tm;
		localtime_r (&now_t, &now_tm);
		gint cy = now_tm.tm_year + 1900;
		gint cm = now_tm.tm_mon + 1;
		if (!g_date_valid_dmy (1, span.start_month, span.start_year)) {
			span.start_year = (span.start_year > 0) ? span.start_year : cy;
			span.start_month = (span.start_month >= 1 && span.start_month <= 12) ? span.start_month : cm;
		}
		if (!g_date_valid_dmy (1, span.end_month, span.end_year)) {
			span.end_year = (span.end_year > 0) ? span.end_year : cy;
			span.end_month = (span.end_month >= 1 && span.end_month <= 12) ? span.end_month : cm;
		}
	}
	gint buckets = 0;
	gchar **x = NULL;
	gint start_total = 0;

	/* Build axis according to granularity */
	if (charts_granularity == CHARTS_GRANULARITY_MONTH)
	{
		buckets = span.count;
		start_total = span.start_year * 12 + (span.start_month - 1);
		x = g_new0 (gchar*, buckets + 1);
		for (gint i = 0; i < buckets; i++)
		{
			gint t = start_total + i;
			gint y = t / 12;
			gint m = t % 12;
			gchar buf[16];
			g_snprintf (buf, sizeof buf, "%04d-%02d", y, m + 1);
			x[i] = g_strdup (buf);
		}
	}
	else
	{
		/* Compute day span from window */
		GDate *gd_start = g_date_new_dmy (1, span.start_month, span.start_year);
		g_date_set_day (gd_start, 1);
		g_date_set_month (gd_start, span.start_month);
		g_date_set_year (gd_start, span.start_year);
		GDate *gd_end = g_date_new_dmy (1, span.end_month, span.end_year);
		g_date_set_day (gd_end, 28);
		while (!g_date_valid_dmy (g_date_get_day (gd_end), span.end_month, span.end_year))
			g_date_set_day (gd_end, g_date_get_day (gd_end) - 1);
		/* adjust to exact win if provided */
		if (win->enabled)
		{
			g_date_set_dmy (gd_start, win->start_day, win->start_month, win->start_year);
			g_date_set_dmy (gd_end, win->end_day, win->end_month, win->end_year);
		}
		gint days = g_date_days_between (gd_start, gd_end) + 1;
		if (charts_granularity == CHARTS_GRANULARITY_DAY)
		{
			buckets = days;
			x = g_new0 (gchar*, buckets + 1);
			for (gint i = 0; i < buckets; i++)
			{
				GDate tmp = *gd_start;
				g_date_add_days (&tmp, i);
				gchar buf[16];
				g_snprintf (buf, sizeof buf, "%04d-%02d-%02d",
				            g_date_get_year (&tmp), g_date_get_month (&tmp), g_date_get_day (&tmp));
				x[i] = g_strdup (buf);
			}
		}
		else /* Week: 7-day buckets from start */
		{
			buckets = (days + 6) / 7;
			x = g_new0 (gchar*, buckets + 1);
			for (gint i = 0; i < buckets; i++)
			{
				GDate tmp = *gd_start;
				g_date_add_days (&tmp, i * 7);
				gchar buf[16];
				g_snprintf (buf, sizeof buf, "%04d-%02d-%02d",
				            g_date_get_year (&tmp), g_date_get_month (&tmp), g_date_get_day (&tmp));
				x[i] = g_strdup (buf);
			}
		}
		g_date_free (gd_start);
		g_date_free (gd_end);
	}

	gdouble *income = g_new0 (gdouble, buckets);
	gdouble *payments = g_new0 (gdouble, buckets);

	for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
	{
		gpointer tr_ptr = it->data;
		gint trn = gsb_data_transaction_get_transaction_number (tr_ptr);
		if (charts_selected_account > 0 &&
			gsb_data_transaction_get_account_number (trn) != charts_selected_account)
			continue;
		if (!charts_date_in_window (gsb_data_transaction_get_date (trn), win))
			continue;
		const GDate *gd = gsb_data_transaction_get_date (trn);
		if (!gd) continue;
		count_for_income++;
		gint idx = -1;
		if (charts_granularity == CHARTS_GRANULARITY_MONTH)
		{
			gint y = g_date_get_year ((GDate*) gd);
			gint m = g_date_get_month ((GDate*) gd);
			idx = (y * 12 + (m - 1)) - start_total;
		}
		else
		{
			/* compute day offset from start of x[0] */
			GDate x0;
			{
				gint yy, mm, dd;
				sscanf (x[0], "%d-%d-%d", &yy, &mm, &dd);
				g_date_set_dmy (&x0, dd, mm, yy);
			}
			gint day_off = g_date_days_between (&x0, (GDate*) gd);
			if (charts_granularity == CHARTS_GRANULARITY_DAY) idx = day_off;
			else idx = day_off / 7;
		}
		if (idx < 0 || idx >= buckets) continue;
		gdouble amt = gsb_real_real_to_double (gsb_data_transaction_get_amount (trn));
		/* Show incomes positive, expenses negative */
		if (amt >= 0.0) income[idx] += amt;
		else payments[idx] += amt; /* keep negative */
	}
	GPtrArray *series = g_ptr_array_new_with_free_func (NULL);
	g_ptr_array_add (series, income);
	g_ptr_array_add (series, payments);
	gchar **names = g_new0 (gchar*, 2 + 1);
	names[0] = g_strdup (_("Income"));
	names[1] = g_strdup (_("Payments"));
	/* Force area chart for income vs payments */
	const gchar *plot_id = "GogAreaPlot";
	gboolean force_stack = FALSE;
	charts_set_plot_multi (income_box, plot_id, _("Incomes vs Payments"), x, series, names, buckets, force_stack);
	g_ptr_array_free (series, FALSE);
	if (income_count)
	{
		gchar buf[128];
			g_snprintf (buf, sizeof buf, _("<small>Transactions: %d</small>"), count_for_income);
			gtk_label_set_markup (GTK_LABEL (income_count), buf);
	}
}

/* Comparator for SeriesEntry names (UTF-8 ascending) */
typedef struct {
	gchar *name;
	gdouble *vals;
} SeriesEntry;
static gint charts_series_entry_cmp (gconstpointer a, gconstpointer b)
{
	const SeriesEntry *ea = *(SeriesEntry* const*) a;
	const SeriesEntry *eb = *(SeriesEntry* const*) b;
	const gchar *la = ea->name ? ea->name : "";
	const gchar *lb = eb->name ? eb->name : "";
	return g_utf8_collate (la, lb);
}

/* Render the grouped timeseries (always stacked) and update its count label */
static void charts_render_grouped_timeseries (const ChartsDateWindow *win, const gchar *title)
{
	GSList *it;
	gint count_for_timeseries = 0;

	/* Recompute top groups similarly to grouped amounts */
	GHashTable *by_group = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
	charts_collect_group_sums (by_group, win, NULL);
	gchar *(*make_label)(gint) = NULL;
	if (charts_group_mode == CHARTS_GROUP_PAYEE) make_label = charts_label_payee;
	else if (charts_group_mode == CHARTS_GROUP_CATEGORY) make_label = charts_label_category;
	else if (charts_group_mode == CHARTS_GROUP_ACCOUNT) make_label = charts_label_account;
	else make_label = charts_label_budgetary_line;
	GPtrArray *top_group = charts_build_topn (by_group, 15, _("Other"), make_label);

	ChartsMonthSpan span = charts_compute_month_span (charts_selected_account, win);
	gint buckets = 0;
	gchar **labels = NULL;
	gint start_total = 0;
	if (charts_granularity == CHARTS_GRANULARITY_MONTH)
	{
		buckets = span.count;
		start_total = span.start_year * 12 + (span.start_month - 1);
		labels = g_new0 (gchar*, buckets + 1);
		for (gint i = 0; i < buckets; i++)
		{
			gint t = start_total + i;
			gint y = t / 12;
			gint m = t % 12;
			gchar buf[16];
			g_snprintf (buf, sizeof buf, "%04d-%02d", y, m + 1);
			labels[i] = g_strdup (buf);
		}
	}
	else
	{
		ChartsDateWindow w2 = *win;
		/* Validate incoming window bounds to avoid invalid dates */
		time_t now_t = time (NULL);
		struct tm now_tm;
		localtime_r (&now_t, &now_tm);
		gint cy = now_tm.tm_year + 1900;
		gint cm = now_tm.tm_mon + 1;
		if (!g_date_valid_dmy (w2.start_day, w2.start_month, w2.start_year)) {
			if (w2.start_year <= 0) w2.start_year = cy;
			if (w2.start_month < 1 || w2.start_month > 12) w2.start_month = cm;
			if (w2.start_day < 1 || w2.start_day > 31) w2.start_day = 1;
		}
		if (!g_date_valid_dmy (w2.end_day, w2.end_month, w2.end_year)) {
			if (w2.end_year <= 0) w2.end_year = cy;
			if (w2.end_month < 1 || w2.end_month > 12) w2.end_month = cm;
			if (w2.end_day < 1 || w2.end_day > 31) w2.end_day = 28;
		}
		GDate gd_start;
		g_date_set_dmy (&gd_start, w2.enabled ? w2.start_day : 1, w2.enabled ? w2.start_month : 1, w2.enabled ? w2.start_year : span.start_year);
		GDate gd_end;
		g_date_set_dmy (&gd_end, w2.enabled ? w2.end_day : 28, w2.enabled ? w2.end_month : span.end_month, w2.enabled ? w2.end_year : span.end_year);
		gint days = g_date_days_between (&gd_start, &gd_end) + 1;
		if (charts_granularity == CHARTS_GRANULARITY_DAY)
		{
			buckets = days;
			labels = g_new0 (gchar*, buckets + 1);
			for (gint i = 0; i < buckets; i++)
			{
				GDate tmp = gd_start; g_date_add_days (&tmp, i);
				gchar buf[16];
				g_snprintf (buf, sizeof buf, "%04d-%02d-%02d",
				            g_date_get_year (&tmp), g_date_get_month (&tmp), g_date_get_day (&tmp));
				labels[i] = g_strdup (buf);
			}
		}
		else
		{
			buckets = (days + 6) / 7;
			labels = g_new0 (gchar*, buckets + 1);
			for (gint i = 0; i < buckets; i++)
			{
				GDate tmp = gd_start; g_date_add_days (&tmp, i * 7);
				gchar buf[16];
				g_snprintf (buf, sizeof buf, "%04d-%02d-%02d",
				            g_date_get_year (&tmp), g_date_get_month (&tmp), g_date_get_day (&tmp));
				labels[i] = g_strdup (buf);
			}
		}
	}

	gint top_k = MIN (charts_topn, (gint) top_group->len);
	/* Collect series entries first, then sort alphabetically by name */
	GPtrArray *entries = g_ptr_array_new_with_free_func (NULL);

	for (gint gi = 0; gi < top_k; gi++)
	{
		ChartsKeyValue *kv = g_ptr_array_index (top_group, gi);
		gdouble *vals = g_new0 (gdouble, buckets);
		gchar *name = charts_sanitize_label (kv->label ? kv->label : _("(unnamed)"));
		gdouble series_sum = 0.0;

		for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
		{
			gpointer tr_ptr2 = it->data;
			gint trn2 = gsb_data_transaction_get_transaction_number (tr_ptr2);
			if (charts_selected_account > 0 &&
				gsb_data_transaction_get_account_number (trn2) != charts_selected_account)
				continue;
			if (!charts_date_in_window (gsb_data_transaction_get_date (trn2), win))
				continue;

			gboolean match = FALSE;
			if (charts_group_mode == CHARTS_GROUP_PAYEE)
				match = (gsb_data_transaction_get_payee_number (trn2) == kv->key);
			else if (charts_group_mode == CHARTS_GROUP_CATEGORY)
				match = (gsb_data_transaction_get_category_number (trn2) == kv->key);
			else if (charts_group_mode == CHARTS_GROUP_ACCOUNT)
				match = (gsb_data_transaction_get_account_number (trn2) == kv->key);
			else
			{
				gint div = gsb_data_transaction_get_budgetary_number (trn2);
				gint sub = gsb_data_transaction_get_sub_budgetary_number (trn2);
				gint key = ((div & 0xFFFF) << 16) | (sub & 0xFFFF);
				match = (key == kv->key);
			}
			if (!match) continue;

			const GDate *gd = gsb_data_transaction_get_date (trn2);
			if (!gd) continue;
			/* apply type filter early to count only included transactions */
			gdouble amt = gsb_real_real_to_double (gsb_data_transaction_get_amount (trn2));
			if (charts_amount_kind == 0 && amt >= 0.0) continue;
			if (charts_amount_kind == 1 && amt < 0.0) continue;
			count_for_timeseries++;
			gint idx = -1;
			if (charts_granularity == CHARTS_GRANULARITY_MONTH)
			{
				gint y = g_date_get_year ((GDate*) gd);
				gint m = g_date_get_month ((GDate*) gd);
				idx = (y * 12 + (m - 1)) - start_total;
			}
			else
			{
				GDate x0;
				{
					gint yy, mm, dd;
					sscanf (labels[0], "%d-%d-%d", &yy, &mm, &dd);
					g_date_set_dmy (&x0, dd, mm, yy);
				}
				gint day_off = g_date_days_between (&x0, (GDate*) gd);
				if (charts_granularity == CHARTS_GRANULARITY_DAY) idx = day_off;
				else idx = day_off / 7;
			}
			if (idx < 0 || idx >= buckets) continue;

			if (amt < 0) amt = -amt;
			vals[idx] += amt;
			series_sum += amt;
		}

		/* Only keep this series if it has at least one transaction (non-zero total) */
		if (series_sum > 0.0)
		{
			SeriesEntry *e = g_new0 (SeriesEntry, 1);
			e->name = name;
			e->vals = vals;
			g_ptr_array_add (entries, e);
		}
		else
		{
			g_free (name);
			g_free (vals);
		}
	}

	/* Sort series alphabetically by name */
	g_ptr_array_sort (entries, charts_series_entry_cmp);

	/* Build final arrays for the plot from sorted entries */
	GPtrArray *series_vals = g_ptr_array_new_with_free_func (NULL);
	gchar **series_names = g_new0 (gchar*, top_k + 1);
	for (gint i = 0; i < (gint) entries->len; i++)
	{
		SeriesEntry *e = g_ptr_array_index (entries, i);
		series_names[i] = e->name; /* transfer ownership to names array */
		g_ptr_array_add (series_vals, e->vals); /* transfer to series_vals */
		/* Do not free e->name or e->vals here; they are owned by arrays now */
	}
	/* Free entries container and the structs only */
	for (gint i = 0; i < (gint) entries->len; i++)
	{
		SeriesEntry *e = g_ptr_array_index (entries, i);
		g_free (e);
	}
	g_ptr_array_free (entries, TRUE);

	/* Grouped time series must be stacked bars; force Category */
	charts_set_plot_multi (timeseries_box, "GogBarColPlot",
						   title,
						   labels, series_vals, series_names, buckets, TRUE);
	g_ptr_array_free (series_vals, FALSE);
	if (timeseries_count)
	{
		gchar buf[128];
		g_snprintf (buf, sizeof buf, _("<small>Transactions: %d</small>"), count_for_timeseries);
		gtk_label_set_markup (GTK_LABEL (timeseries_count), buf);
	}

	g_ptr_array_free (top_group, TRUE);
	g_hash_table_destroy (by_group);
}

/* Generic renderer for grouped timeseries by a specific mode into target box */
static void charts_render_grouped_timeseries_for (ChartsGroupMode mode,
						  GtkWidget *target_box,
						  GtkWidget *count_label,
						  const ChartsDateWindow *win,
						  const gchar *title)
{
	ChartsGroupMode saved = charts_group_mode;
	charts_group_mode = mode;
	/* Reuse the existing implementation by temporarily redirecting globals */
	GtkWidget *saved_box = timeseries_box;
	GtkWidget *saved_count = timeseries_count;
	timeseries_box = target_box;
	timeseries_count = count_label;
	charts_render_grouped_timeseries (win, title);
	/* Restore */
	timeseries_box = saved_box;
	timeseries_count = saved_count;
	charts_group_mode = saved;
	(void) title; /* title currently fixed in renderer */
}

/*
 * charts_refresh:
 * Aggregates data as per UI filters and redraws:
 *  - Grouped amounts (bar/column)
 *  - Income vs Payments timeseries (line/bar/stacked)
 *  - Grouped timeseries (always stacked bars)
 * Updates per-chart transaction counters.
 */
static void charts_refresh (void)
{
	ChartsDateWindow win = charts_compute_date_window ();
	charts_render_grouped_amounts (&win);
	charts_render_income_vs_payments (&win);
	/* Grouped time series per selected toggles */
	if (ts_payee_box)
		gtk_widget_set_visible (gtk_widget_get_parent (ts_payee_box), charts_show_payees);
	if (ts_category_box)
		gtk_widget_set_visible (gtk_widget_get_parent (ts_category_box), charts_show_categories);
	if (ts_budget_box)
		gtk_widget_set_visible (gtk_widget_get_parent (ts_budget_box), charts_show_budgets);
	if (charts_show_payees)
		charts_render_grouped_timeseries_for (CHARTS_GROUP_PAYEE, ts_payee_box, ts_payee_count, &win, _("Evolution by payee"));
	if (charts_show_categories)
		charts_render_grouped_timeseries_for (CHARTS_GROUP_CATEGORY, ts_category_box, ts_category_count, &win, _("Evolution by category"));
	if (charts_show_budgets)
		charts_render_grouped_timeseries_for (CHARTS_GROUP_BUDGET, ts_budget_box, ts_budget_count, &win, _("Evolution by budgetary line"));
}
#endif /* HAVE_GOFFICE */
#ifdef HAVE_GOFFICE
/* Combo handler: updates selected account and refreshes charts. */
static void charts_on_account_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	if (!account_ids) return;
	gint idx = gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	if (idx < 0 || idx >= (gint) account_ids->len) return;
	charts_selected_account = g_array_index (account_ids, gint, idx);
	charts_onglet_refresh_from_notebook ();
}

/* Combo handler: updates grouping (Payee/Category/Account) and refreshes charts. */
static void charts_on_group_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	charts_group_mode = (ChartsGroupMode) gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	charts_onglet_refresh_from_notebook ();
}

static void charts_on_topn_changed (GtkSpinButton *b, gpointer user_data)
{
	(void) user_data;
	charts_topn = gtk_spin_button_get_value_as_int (b);
	charts_onglet_refresh_from_notebook ();
}

/* Combo handler: applies date preset; auto-fills From/To when non-Custom. */
static void charts_on_date_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	charts_date_range = (ChartsDateRange) gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	/* If Custom selected, do not auto-fill, just refresh with current From/To (if any) */
	if (charts_date_range == CHARTS_DATE_RANGE_CUSTOM)
	{
		/* Wait for both From/To to be set before refreshing */
		charts_maybe_refresh_dates ();
		return;
	}
	/* Auto-fill From/To based on selected preset */
	/* Important: clear explicit overrides before computing preset window */
	charts_from_set = FALSE;
	charts_to_set = FALSE;
	ChartsDateWindow w = charts_compute_date_window ();
	if (w.enabled)
	{
		/* Block signals to avoid re-entrant refresh while setting text */
		g_signal_handlers_block_by_func (from_entry, G_CALLBACK (charts_on_from_changed), NULL);
		g_signal_handlers_block_by_func (to_entry, G_CALLBACK (charts_on_to_changed), NULL);
		/* set dates using calendar entries */
		GDate gd_from, gd_to;
		g_date_set_dmy (&gd_from, w.start_day, w.start_month, w.start_year);
		g_date_set_dmy (&gd_to, w.end_day, w.end_month, w.end_year);
		gsb_calendar_entry_set_date (from_entry, &gd_from);
		gsb_calendar_entry_set_date (to_entry, &gd_to);
		g_signal_handlers_unblock_by_func (from_entry, G_CALLBACK (charts_on_from_changed), NULL);
		g_signal_handlers_unblock_by_func (to_entry, G_CALLBACK (charts_on_to_changed), NULL);
		/* Set explicit flags so window uses these exact dates */
		charts_from_set = TRUE;
		charts_from_y = w.start_year; charts_from_m = w.start_month; charts_from_d = w.start_day;
		charts_to_set = TRUE;
		charts_to_y = w.end_year; charts_to_m = w.end_month; charts_to_d = w.end_day;
	}
	/* For presets, we auto-set both dates -> refresh immediately */
	charts_maybe_refresh_dates ();
}

/* (removed) charts_parse_yyyy_mm_dd was unused */

/*
 * charts_on_from_changed:
 * Validates and sets explicit From date; switches preset to Custom and refreshes.
 * Empty entry clears explicit From.
 */
static void charts_on_from_changed (GtkEditable *editable, gpointer user_data)
{
	(void) user_data;
	GDate *gd = gsb_calendar_entry_get_date (GTK_WIDGET (editable));
	if (!gd)
	{
		/* empty clears filter */
		if (charts_from_set) { charts_from_set = FALSE; charts_onglet_refresh_from_notebook (); }
		return;
	}
	charts_from_y = g_date_get_year (gd);
	charts_from_m = g_date_get_month (gd);
	charts_from_d = g_date_get_day (gd);
	charts_from_set = TRUE;
	g_date_free (gd);
	/* switch preset to Custom without triggering preset handler */
	g_signal_handlers_block_by_func (date_combo, G_CALLBACK (charts_on_date_changed), NULL);
	gtk_combo_box_set_active (GTK_COMBO_BOX (date_combo), CHARTS_DATE_RANGE_CUSTOM);
	g_signal_handlers_unblock_by_func (date_combo, G_CALLBACK (charts_on_date_changed), NULL);
	charts_maybe_refresh_dates ();
}

/*
 * charts_on_to_changed:
 * Validates and sets explicit To date; switches preset to Custom and refreshes.
 * Empty entry clears explicit To.
 */
static void charts_on_to_changed (GtkEditable *editable, gpointer user_data)
{
	(void) user_data;
	GDate *gd = gsb_calendar_entry_get_date (GTK_WIDGET (editable));
	if (!gd)
	{
		if (charts_to_set) { charts_to_set = FALSE; charts_onglet_refresh_from_notebook (); }
		return;
	}
	charts_to_y = g_date_get_year (gd);
	charts_to_m = g_date_get_month (gd);
	charts_to_d = g_date_get_day (gd);
	charts_to_set = TRUE;
	g_date_free (gd);
	g_signal_handlers_block_by_func (date_combo, G_CALLBACK (charts_on_date_changed), NULL);
	gtk_combo_box_set_active (GTK_COMBO_BOX (date_combo), CHARTS_DATE_RANGE_CUSTOM);
	g_signal_handlers_unblock_by_func (date_combo, G_CALLBACK (charts_on_date_changed), NULL);
	charts_maybe_refresh_dates ();
}

/* Combo handler: updates Day/Week/Month granularity and refreshes charts. */
static void charts_on_granularity_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	charts_granularity = (ChartsGranularity) gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	charts_onglet_refresh_from_notebook ();
}

/* Combo handler: updates transaction kind (Expenses/Incomes) and refreshes. */
static void charts_on_type_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	charts_amount_kind = (ChartsAmountKind) gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	charts_onglet_refresh_from_notebook ();
}

/* Combo handler: updates visual chart style (Lines/Stacked bars/Bars) only. */
static void charts_on_style_changed (GtkComboBoxText *combo, gpointer user_data)
{
	(void) user_data;
	charts_style = (ChartsStyle) gtk_combo_box_get_active (GTK_COMBO_BOX (combo));
	charts_onglet_refresh_from_notebook ();
}

/* Toggle handlers for payees/categories/budgets visibility */
static void charts_on_toggle_group (GtkToggleButton *b, gpointer data)
{
	gint which = GPOINTER_TO_INT (data);
	gboolean on = gtk_toggle_button_get_active (b);
	if (which == 0) charts_show_payees = on;
	else if (which == 1) charts_show_categories = on;
	else charts_show_budgets = on;
	charts_onglet_refresh_from_notebook ();
}
#endif /* HAVE_GOFFICE */

/* (forward declarations already provided at top of file) */

/*
 * charts_onglet_create_charts_tab:
 * Builds and returns the Charts tab UI (filters + three charts), connects
 * all signals, and performs the initial populate/refresh.
 *
 * Returns: root GtkWidget of the Charts tab.
 */
GtkWidget *charts_onglet_create_charts_tab (void)
{
	if (charts_root && GTK_IS_WIDGET (charts_root))
		return charts_root;

	charts_root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_margin_top (charts_root, MARGIN_TOP);
	gtk_widget_set_margin_bottom (charts_root, MARGIN_BOTTOM);
	gtk_widget_set_margin_start (charts_root, MARGIN_START);
	gtk_widget_set_margin_end (charts_root, MARGIN_END);

#ifdef HAVE_GOFFICE
	{
		GtkWidget *grid;
		GtkWidget *lbl;

		/* Top row: put Filters and Display frames side by side (Filters narrower) */
		GtkWidget *top_row = gtk_grid_new ();
		gtk_grid_set_column_spacing (GTK_GRID (top_row), 10);
		gtk_grid_set_row_spacing (GTK_GRID (top_row), 0);
		gtk_grid_set_column_homogeneous (GTK_GRID (top_row), TRUE); /* 3 equal columns; filters spans 1, display spans 2 */
		gtk_box_pack_start (GTK_BOX (charts_root), top_row, FALSE, FALSE, 0);

		/* Frame: Filters (spans 2 columns) */
		GtkWidget *filters_frame = gtk_frame_new (_("Filters"));
		gtk_grid_attach (GTK_GRID (top_row), filters_frame, 0, 0, 2, 1);
		GtkWidget *controls = gtk_grid_new ();
		gtk_grid_set_column_spacing (GTK_GRID (controls), 12);
		gtk_grid_set_row_spacing (GTK_GRID (controls), 4);
		gtk_container_add (GTK_CONTAINER (filters_frame), controls);
		gtk_widget_set_hexpand (controls, TRUE);

		GtkWidget *left_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
		GtkWidget *right_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
		gtk_widget_set_hexpand (left_col, TRUE);
		gtk_widget_set_hexpand (right_col, TRUE);
		gtk_grid_set_column_homogeneous (GTK_GRID (controls), TRUE);
		gtk_grid_attach (GTK_GRID (controls), left_col, 0, 0, 1, 1);
		gtk_grid_attach (GTK_GRID (controls), right_col, 1, 0, 1, 1);

		/* Left: Account */
		lbl = gtk_label_new (_("Account"));
		gtk_widget_set_halign (lbl, GTK_ALIGN_START);
		gtk_box_pack_start (GTK_BOX (left_col), lbl, FALSE, FALSE, 0);
		account_combo = gtk_combo_box_text_new ();
		gtk_widget_set_hexpand (account_combo, TRUE);
		gtk_box_pack_start (GTK_BOX (left_col), account_combo, FALSE, FALSE, 0);
		/* Populate accounts using helper */
		charts_populate_accounts ();
		g_signal_connect (account_combo, "changed", G_CALLBACK (charts_on_account_changed), NULL);

		/* Type: under Account in left frame */
		lbl = gtk_label_new (_("Type"));
		gtk_widget_set_halign (lbl, GTK_ALIGN_START);
		gtk_box_pack_start (GTK_BOX (left_col), lbl, FALSE, FALSE, 0);
		type_combo = gtk_combo_box_text_new ();
		gtk_widget_set_hexpand (type_combo, TRUE);
		gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (type_combo), _("Expenses"));
		gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (type_combo), _("Incomes"));
		gtk_combo_box_set_active (GTK_COMBO_BOX (type_combo), 0);
		gtk_box_pack_start (GTK_BOX (left_col), type_combo, FALSE, FALSE, 0);
		g_signal_connect (type_combo, "changed", G_CALLBACK (charts_on_type_changed), NULL);

		/* Right: Date filters */
		lbl = gtk_label_new (_("Date range"));
		gtk_widget_set_halign (lbl, GTK_ALIGN_START);
		gtk_box_pack_start (GTK_BOX (right_col), lbl, FALSE, FALSE, 0);
		date_combo = gtk_combo_box_text_new ();
		gtk_widget_set_hexpand (date_combo, TRUE);
		{
			const gchar *ranges[] = {
				_("Last month"),
				_("Last 6 months"),
				_("Last year"),
				_("This year"),
				_("Last 2 years"),
				_("Last 5 years"),
				_("All time"),
				_("Custom"),
			};
			for (guint i = 0; i < G_N_ELEMENTS (ranges); i++)
				gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (date_combo), ranges[i]);
		}
		gtk_combo_box_set_active (GTK_COMBO_BOX (date_combo), 6);
		gtk_box_pack_start (GTK_BOX (right_col), date_combo, FALSE, FALSE, 0);
		g_signal_connect (date_combo, "changed", G_CALLBACK (charts_on_date_changed), NULL);

		GtkWidget *range_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
		gtk_box_pack_start (GTK_BOX (right_col), range_row, FALSE, FALSE, 0);
		lbl = gtk_label_new (_("From:"));
		gtk_box_pack_start (GTK_BOX (range_row), lbl, FALSE, FALSE, 0);
		from_entry = gsb_calendar_entry_new (FALSE);
		gtk_widget_set_hexpand (from_entry, TRUE);
		gtk_box_pack_start (GTK_BOX (range_row), from_entry, TRUE, FALSE, 0);
		g_signal_connect (from_entry, "changed", G_CALLBACK (charts_on_from_changed), NULL);

		lbl = gtk_label_new (_("To:"));
		gtk_box_pack_start (GTK_BOX (range_row), lbl, FALSE, FALSE, 0);
		to_entry = gsb_calendar_entry_new (FALSE);
		gtk_widget_set_hexpand (to_entry, TRUE);
		gtk_box_pack_start (GTK_BOX (range_row), to_entry, TRUE, FALSE, 0);
		g_signal_connect (to_entry, "changed", G_CALLBACK (charts_on_to_changed), NULL);

		lbl = gtk_label_new (_("Granularity"));
		gtk_widget_set_halign (lbl, GTK_ALIGN_START);
		gtk_box_pack_start (GTK_BOX (right_col), lbl, FALSE, FALSE, 0);
		granularity_combo = gtk_combo_box_text_new ();
		gtk_widget_set_hexpand (granularity_combo, TRUE);
		gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (granularity_combo), _("Day"));
		gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (granularity_combo), _("Week"));
		gtk_combo_box_text_append_text (GTK_COMBO_BOX_TEXT (granularity_combo), _("Month"));
		gtk_combo_box_set_active (GTK_COMBO_BOX (granularity_combo), 2);
		gtk_box_pack_start (GTK_BOX (right_col), granularity_combo, FALSE, FALSE, 0);
		g_signal_connect (granularity_combo, "changed", G_CALLBACK (charts_on_granularity_changed), NULL);

		/* Frame: Display (spans two columns) */
		GtkWidget *display_frame = gtk_frame_new (_("Display"));
		gtk_grid_attach (GTK_GRID (top_row), display_frame, 2, 0, 1, 1);
		GtkWidget *display_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
		gtk_container_add (GTK_CONTAINER (display_frame), display_box);
		/* Top N selector inside Display */
		{
			GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
			GtkWidget *l = gtk_label_new (_("Top N:"));
			gtk_box_pack_start (GTK_BOX (h), l, FALSE, FALSE, 0);
			topn_spin = gtk_spin_button_new_with_range (1, 30, 1);
			gtk_spin_button_set_value (GTK_SPIN_BUTTON (topn_spin), charts_topn);
			gtk_box_pack_start (GTK_BOX (h), topn_spin, FALSE, FALSE, 0);
			gtk_box_pack_start (GTK_BOX (display_box), h, FALSE, FALSE, 0);
			g_signal_connect (topn_spin, "value-changed", G_CALLBACK (charts_on_topn_changed), NULL);
		}
		/* Checkboxes row inside Display */
		{
			GtkWidget *h = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
			chk_payees = gtk_check_button_new_with_label (_("Payees"));
			chk_categories = gtk_check_button_new_with_label (_("Categories"));
			chk_budgets = gtk_check_button_new_with_label (_("Budgetary lines"));
			gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chk_payees), charts_show_payees);
			gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chk_categories), charts_show_categories);
			gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chk_budgets), charts_show_budgets);
			gtk_box_pack_start (GTK_BOX (h), chk_payees, FALSE, FALSE, 0);
			gtk_box_pack_start (GTK_BOX (h), chk_categories, FALSE, FALSE, 0);
			gtk_box_pack_start (GTK_BOX (h), chk_budgets, FALSE, FALSE, 0);
			gtk_box_pack_start (GTK_BOX (display_box), h, FALSE, FALSE, 0);
			g_signal_connect (chk_payees, "toggled", G_CALLBACK (charts_on_toggle_group), GINT_TO_POINTER (0));
			g_signal_connect (chk_categories, "toggled", G_CALLBACK (charts_on_toggle_group), GINT_TO_POINTER (1));
			g_signal_connect (chk_budgets, "toggled", G_CALLBACK (charts_on_toggle_group), GINT_TO_POINTER (2));
		}

		grid = gtk_grid_new ();
		gtk_grid_set_row_spacing (GTK_GRID (grid), 10);
		gtk_grid_set_column_spacing (GTK_GRID (grid), 10);
		gtk_box_pack_start (GTK_BOX (charts_root), grid, TRUE, TRUE, 0);
		gtk_widget_show (grid);

		/* Aggregate replaced by three pies: Payee, Category, Budgetary lines */
		{
			GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
			gtk_grid_attach (GTK_GRID (grid), row, 0, 0, 2, 1);
			/* Three containers */
			pie_payee_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
			gtk_box_pack_start (GTK_BOX (row), pie_payee_box, TRUE, TRUE, 0);

			pie_category_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
			gtk_box_pack_start (GTK_BOX (row), pie_category_box, TRUE, TRUE, 0);

			pie_budget_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
			gtk_box_pack_start (GTK_BOX (row), pie_budget_box, TRUE, TRUE, 0);
			gtk_widget_set_hexpand (row, TRUE);
			gtk_widget_set_vexpand (row, TRUE);
			gtk_widget_show (row);
			/* Compute and render pies using current filters */
			{
				ChartsDateWindow dw = charts_compute_date_window ();
				GHashTable *acc = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
				gint count = 0;
				charts_collect_group_sums (acc, &dw, &count);
				GPtrArray *top = charts_build_topn (acc, charts_topn, _("Other"), charts_label_payee);
				charts_set_plot_1d (pie_payee_box, "GogPiePlot", _("By payee"), top, 0);
				g_ptr_array_free (top, TRUE);
				g_hash_table_destroy (acc);
			}
			{
				GHashTable *acc = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
				/* Re-aggregate by category */
				GSList *it;
				gint dummy = 0;
				ChartsDateWindow dw = charts_compute_date_window ();
				for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
				{
					gint tr = gsb_data_transaction_get_transaction_number (it->data);
					if (charts_selected_account > 0 &&
						gsb_data_transaction_get_account_number (tr) != charts_selected_account)
						continue;
					if (!charts_date_in_window (gsb_data_transaction_get_date (tr), &dw))
						continue;
					gdouble v = gsb_real_real_to_double (gsb_data_transaction_get_amount (tr));
					if (charts_amount_kind == CHARTS_AMOUNT_EXPENSES && v >= 0.0) continue;
					if (charts_amount_kind == CHARTS_AMOUNT_INCOMES && v < 0.0) continue;
					if (v < 0.0) v = -v;
					charts_accum_add (acc, gsb_data_transaction_get_category_number (tr), v);
					dummy++;
				}
				GPtrArray *top = charts_build_topn (acc, charts_topn, _("Other"), charts_label_category);
				charts_set_plot_1d (pie_category_box, "GogPiePlot", _("By category"), top, 0);
				g_ptr_array_free (top, TRUE);
				g_hash_table_destroy (acc);
			}
			{
				/* Placeholder: budgetary lines aggregation not wired yet; reuse category for now */
				GHashTable *acc = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
				GSList *it;
				ChartsDateWindow dw = charts_compute_date_window ();
				for (it = gsb_data_transaction_get_complete_transactions_list (); it; it = it->next)
				{
					gint tr = gsb_data_transaction_get_transaction_number (it->data);
					if (charts_selected_account > 0 &&
						gsb_data_transaction_get_account_number (tr) != charts_selected_account)
						continue;
					if (!charts_date_in_window (gsb_data_transaction_get_date (tr), &dw))
						continue;
					gdouble v = gsb_real_real_to_double (gsb_data_transaction_get_amount (tr));
					if (charts_amount_kind == CHARTS_AMOUNT_EXPENSES && v >= 0.0) continue;
					if (charts_amount_kind == CHARTS_AMOUNT_INCOMES && v < 0.0) continue;
					if (v < 0.0) v = -v;
					/* TODO: replace with budgetary line id getter when available */
					charts_accum_add (acc, gsb_data_transaction_get_category_number (tr), v);
				}
				GPtrArray *top = charts_build_topn (acc, charts_topn, _("Other"), charts_label_category);
				charts_set_plot_1d (pie_budget_box, "GogPiePlot", _("By budgetary line"), top, 0);
				g_ptr_array_free (top, TRUE);
				g_hash_table_destroy (acc);
			}
		}

		/* Time series row: three side-by-side containers matching pies */
		{
			GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
			gtk_grid_attach (GTK_GRID (grid), row, 0, 1, 2, 1);
			/* Payees, Categories, Budgetary lines timeseries (factorized) */
			charts_add_timeseries_section (&ts_payee_box, &ts_payee_count, row);
			charts_add_timeseries_section (&ts_category_box, &ts_category_count, row);
			charts_add_timeseries_section (&ts_budget_box, &ts_budget_count, row);
			gtk_widget_set_hexpand (row, TRUE);
			gtk_widget_set_vexpand (row, TRUE);
			gtk_widget_show (row);
		}

		/* Income vs Payments timeseries with vline overlay */
		{
			GtkWidget *v = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
			GtkWidget *income_overlay = gtk_overlay_new ();
			income_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
			gtk_container_add (GTK_CONTAINER (income_overlay), income_box);
			/* Add vline drawing area overlay and bind to income_box for motion updates */
			income_vline = gtk_drawing_area_new ();
			/* Listen for events at overlay level too (in case graph widget doesn't get them) */
			gtk_widget_add_events (income_overlay, GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK);
			g_signal_connect (income_overlay, "motion-notify-event", G_CALLBACK (charts_on_motion), NULL);
			g_signal_connect (income_overlay, "enter-notify-event", G_CALLBACK (charts_on_enter), NULL);
			gtk_widget_set_hexpand (income_vline, TRUE);
			gtk_widget_set_vexpand (income_vline, TRUE);
			g_signal_connect (income_vline, "draw", G_CALLBACK (charts_on_income_draw), NULL);
			gtk_overlay_add_overlay (GTK_OVERLAY (income_overlay), income_vline);
			/* Ensure events pass through overlay children to graph */
#if GTK_CHECK_VERSION(3,16,0)
			gtk_overlay_set_overlay_pass_through (GTK_OVERLAY (income_overlay), income_vline, TRUE);
#endif
			/* Store reference on both the chart box and the overlay for easy lookup */
			g_object_set_data (G_OBJECT (income_box), "vline-darea", income_vline);
			g_object_set_data (G_OBJECT (income_overlay), "vline-darea", income_vline);
			gtk_box_pack_start (GTK_BOX (v), income_overlay, TRUE, TRUE, 0);
			income_count = gtk_label_new ("");
			gtk_label_set_use_markup (GTK_LABEL (income_count), TRUE);
			gtk_widget_set_halign (income_count, GTK_ALIGN_START);
			gtk_box_pack_start (GTK_BOX (v), income_count, FALSE, FALSE, 0);
			gtk_grid_attach (GTK_GRID (grid), v, 0, 2, 2, 1);
			gtk_widget_set_hexpand (v, TRUE);
			gtk_widget_set_vexpand (v, TRUE);
			gtk_widget_set_hexpand (income_overlay, TRUE);
			gtk_widget_set_vexpand (income_overlay, TRUE);
			gtk_widget_show (income_overlay);
			gtk_widget_show (v);
		}

		charts_refresh ();

		/* Show chart tooltips immediately (no delay) */
		{
			GtkSettings *settings = gtk_settings_get_default ();
			if (settings)
			{
				g_object_set (settings,
							  "gtk-tooltip-timeout", 0,
							  "gtk-tooltip-browse-timeout", 0,
							  "gtk-tooltip-browse-mode-timeout", 0,
							  NULL);
			}
		}
	}
#else
	gtk_box_pack_start (GTK_BOX (charts_root),
						gtk_label_new (_("Charts require GOffice support.")),
						FALSE,
						FALSE,
						0);
#endif

	/* Ensure the page and its children are visible when selected */
	gtk_widget_show_all (charts_root);

	return charts_root;
}

/*
 * charts_onglet_refresh_from_notebook:
 * Public API used by navigation to refresh the Charts page content.
 */
void charts_onglet_refresh_from_notebook (void)
{
#ifdef HAVE_GOFFICE
	if (!charts_root)
		return;
	charts_refresh ();
#else
	(void) charts_root;
#endif
}

/* Local Variables: */
/* c-basic-offset: 4 */
/* End: */

