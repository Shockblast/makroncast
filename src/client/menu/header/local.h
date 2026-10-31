/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Ported to Makroncast (Yamagi Q2 base)
 */

#ifndef UI_LOCAL_H
#define UI_LOCAL_H

#include "../../header/client.h"
#include "../../../common/header/memory.h"


// Makroncast / Yamagi compatibility layer
#define UI_Malloc(s) Z_TagMalloc(s, TAG_UI)
// #define UI_Mallocz(s) Z_TagMalloc(s, TAG_GAME); Mem_Zero(s, sizeof(*s)) // INVALID MACRO
static inline void *UI_Mallocz(size_t size) {
	void *ptr = Z_TagMalloc(size, TAG_UI);
	if (ptr) Mem_Zero(ptr, size);
	return ptr;
}
#define UI_CopyString(s) CopyString(s) // Use Yamagi's CopyString or implement a wrapper

#define MIN_MENU_ITEMS  64
#define MAX_MENU_ITEMS  256

#define UI_DEFAULT_FILE "mkdc.menu"

// Define color_t if not present in client.h
typedef union {
	uint32_t u32;
	uint8_t u8[4];
	struct {
		uint8_t r, g, b, a;
	};
} color_t;


typedef enum {
	MTYPE_BAD,
	MTYPE_SLIDER,
	MTYPE_LIST,
	MTYPE_ACTION,
	MTYPE_SPINCONTROL,
	MTYPE_SEPARATOR,
	MTYPE_FIELD,
	MTYPE_BITFIELD,
	MTYPE_PAIRS,
	MTYPE_STRINGS,
	MTYPE_VALUES,
	MTYPE_TOGGLE,
	MTYPE_STATIC,
	MTYPE_KEYBIND,
	MTYPE_BITMAP,
	MTYPE_SAVEGAME,
	MTYPE_LOADGAME,
	MTYPE_VMUCARD,
	MTYPE_VMUHEADER,
	MTYPE_IMAGESPINCONTROL,
	MTYPE_EPISODE,
	MTYPE_UNIT,
	MTYPE_MODEL,
	MTYPE_MODELS,
	MTYPE_SKINS,
} menuType_t;

#ifndef BIT
#define BIT(x) (1<<(x))
#endif

#define QMF_LEFT_JUSTIFY	BIT(0)
#define QMF_GRAYED			BIT(1)
#define QMF_NUMBERSONLY		BIT(2)
#define QMF_HASFOCUS		BIT(3)
#define QMF_HIDDEN			BIT(4)
#define QMF_DISABLED		BIT(5)
#define QMF_CUSTOM_COLOR	BIT(6)
#define QMF_CLAMP			BIT(7)

typedef enum {
	QMS_NOTHANDLED,
	QMS_SILENT,
	QMS_IN,
	QMS_MOVE,
	QMS_OUT,
	QMS_BEEP
} menuSound_t;

// Console char dimensions (8x8 typically)
#define CONCHAR_WIDTH   8
#define CONCHAR_HEIGHT  8

#define RCOLUMN_OFFSET  (CONCHAR_WIDTH * 2)
#define LCOLUMN_OFFSET -RCOLUMN_OFFSET

#define GENERIC_SPACING(x)   ((x) + (x) / 4)

#define MENU_SPACING	GENERIC_SPACING(CONCHAR_HEIGHT)

#define DOUBLE_CLICK_DELAY	300

#define UI_IsItemSelectable(item) \
	((item)->type != MTYPE_SEPARATOR && \
	 (item)->type != MTYPE_STATIC && \
	 !((item)->flags & (QMF_GRAYED | QMF_HIDDEN | QMF_DISABLED)))

// FORWARD DECLARATIONS
struct menuFrameWork_s;

typedef enum {
	MA_LEFT,
	MA_CENTER,
	MA_RIGHT,
	MA_TOP,
	MA_MIDDLE,
	MA_BOTTOM
} menuAlign_t;

typedef struct menuFrameWork_s {
	// list_t  entry; // Linked list entry ?? We might need to implement list functionality or use a simple array
	struct menuFrameWork_s *next; // Simple linked list for now

	char	*name, *title, *status;

	void	**items;

	int	 nitems;
	
	int	 cursor; // Selected item index

	qboolean compact;
	qboolean transparent;
	qboolean keywait;

	// qhandle_t image; // Replaces with image_t*
	char *bgName;
	color_t color;
	int y1, y2;

	int mins[2];
	int maxs[2];

	/* Grid layout (HTML-like). grid_cols <= 1 = legacy single column.
	   grid_weight[c] > 0 = proportional width, 0 = equal share.
	   grid_flow 0 = row-major (fill rows), 1 = column-major
	   (independent per-column stacks, `col` switches column). */
	int grid_cols;
	int grid_pad_x;
	int grid_pad_y;
	int grid_weight[8];
	int grid_flow;
	int sized_w;
	int sized_h;

	/* Scrolling: scroll = pixel offset of the visible window top.
	   content_h = total layout height (max item bottom).
	   origin_y: raw per-menu top override (0 = auto banner/title/60). */
	int scroll;
	int content_h;
	int origin_y;

	char *bannerName;
	// vrect_t banner_rc; 
	int banner_width, banner_height;

	char *plaqueName;
	int plaque_width, plaque_height;

	char *logoName;
	int logo_width, logo_height;

	// Function pointers - adapted from Q2Pro
	qboolean (*push)(struct menuFrameWork_s *);
	void (*pop)(struct menuFrameWork_s *);
	void (*expose)(struct menuFrameWork_s *);
	void (*draw)(struct menuFrameWork_s *);
	void (*size)(struct menuFrameWork_s *);
	void (*release)(struct menuFrameWork_s *);
	menuSound_t (*keydown)(struct menuFrameWork_s *, int);

	struct {
		int item_h;
		int item_spacing_y;
		int val_spacing_x;
		int char_w;
		int margin;
	} spacing;
} menuFrameWork_t;

typedef struct menuCommon_s {
	menuType_t type;
	int id;
	char *name;
	menuFrameWork_t *parent;
	color_t color;
	// vrect_t rect;
	int rect_x, rect_y, rect_w, rect_h;
	
	char *status;

	int x, y;
	int width, height;

	/* Grid placement. grid_explicit is set by the `cell` command;
	   otherwise Menu_Size auto-flows the item. */
	int grid_col;
	int grid_row;
	int grid_span;
	menuAlign_t halign;
	menuAlign_t valign;
	qboolean grid_explicit;
	qboolean grid_newcol;

	int flags;
	int uiFlags;

	menuSound_t (*activate)(struct menuCommon_s *);
	menuSound_t (*change)(struct menuCommon_s *);
	menuSound_t (*keydown)(struct menuCommon_s *, int key);
	menuSound_t (*charevent)(struct menuCommon_s *, int ch);
	menuSound_t (*focus)(struct menuCommon_s *, qboolean gain);
	void (*draw)(struct menuCommon_s *);
} menuCommon_t;

// Other widget structs...
typedef struct {
	menuCommon_t generic;
	// inputField_t field; // Need to verify if Yamagi has an input field struct similar to this
	// Placeholder for field:
	char buffer[256]; 
	int cursor;
	int scroll;
	
	const char *cvarname;
	int width;
} menuField_t;

#define SLIDER_RANGE 10

typedef struct {
	menuCommon_t generic;
	const char *cvarname;
	qboolean modified;

	float minvalue;
	float maxvalue;
	float curvalue;
	float step;
} menuSlider_t;

typedef struct {
	menuCommon_t generic;
	const char *cvarname;

	char	**itemnames;
	char	**itemvalues;
	int	 numItems;
	int	 curvalue;

	int		 mask;
	qboolean		negate;

	// for image spin control
	char *path;
	char *filter;
} menuSpinControl_t;

typedef struct {
	menuSpinControl_t   spin;
} menuEpisodeSelector_t;

typedef struct {
	menuSpinControl_t   spin;
	int				 *itemindices;
} menuUnitSelector_t;

typedef struct {
	menuCommon_t generic;
	char *cmd;
} menuAction_t;

/* VMU slot row (load or save menu). Label is dynamic ("3: base2").
   DC: slot 0-9 -> loadvmu/savevmu. PC: classic save dirs. */
typedef struct {
	menuCommon_t generic;
	char label[96];
	int slot;		/* DC VMU slot, or classic index */
	char dirname[32];	/* PC classic save dir */
	qboolean used;	/* set by refresh (DC: slot file exists) */
} menuSaveGame_t;

/* VMU card row (a1..d2). Dynamic label + free space, hidden when
   no card. Selecting sets vmu_port/unit. */
typedef struct {
	menuCommon_t generic;
	char label[96];
	int port;
	int unit;
} menuCard_t;

/* VMU menu section header (free/required/copy status line). The
   label is rewritten by UI_VMURefreshMenu. */
typedef struct {
	menuCommon_t generic;
	char label[128];
} menuHeader_t;

typedef struct {
	menuCommon_t generic;
} menuSeparator_t;

typedef struct {
	menuCommon_t	generic;
	int			 maxChars;
} menuStatic_t;

typedef struct {
	menuCommon_t generic;
	char *picName;
	char *cmd;
} menuBitmap_t;

typedef struct {
	menuCommon_t	generic;
	char			binding[32];
	char			altbinding[32];
	char			*cmd;
	char			*altstatus;
} menuKeybind_t;

typedef struct {
	menuCommon_t generic;
	const char *cvarname;
} menuModel_t;

typedef struct {
	menuCommon_t generic;
	const char *cvarname; /* combined "model/skin" cvar */
	char **items;         /* model dirs (models) or skin names (skins) */
	int nitems;
	int cur;
	char model[64];       /* skins: model part the list was built for */
	qboolean is_models;   /* true = model list, false = skin list */
} menuModelSkin_t;

// GLOBAL STATE
typedef struct {
	qboolean initialized;
	unsigned realtime;
	int width, height;
	float scale;
	// ... other global UI state
	
	struct image_s *backgroundHandle;
	struct image_s *cursorHandle;
	struct image_s *bitmapCursors[15];

	struct {
		color_t background;
		color_t normal;
		color_t active;
		color_t selection;
		color_t disabled;
	} color;
	
	char *fallbackBgName; // Global background from script
	
	struct {
		int item_h;
		int item_spacing_y;
		int val_spacing_x;
		int char_w;
		int margin;
	} spacing;

	char cursorText[16];
} uiStatic_t;

extern uiStatic_t uis;
extern menuFrameWork_t *ui_menus; // Head of linked list of parsed menus

// API
void UI_Init(void);
void UI_Shutdown(void);
void UI_LoadScript(void);
qboolean UI_LoadMenuFile(const char *path);
void UI_ClearMenus(void);
menuFrameWork_t *UI_FindMenu(const char *name);
void UI_PushMenu(menuFrameWork_t *menu);
void UI_PopMenu(void);
void UI_Draw(void);
void UI_DrawBackground(void);
int UI_MenuDepth(void);
void UI_Key_Event(int key);

// Commands
void UI_Menu_Main_f(void);
void UI_Menu_Push_f(void);
void UI_Menu_Pop_f(void);
void UI_Menu_Load_f(void);
void UI_Menu_Goto_f(void);
void UI_Menu_Key_f(void);
void UI_Menu_Info_f(void);
void UI_ForceMenuOff(void);
void UI_VmuRefresh_f(void);
void UI_Menu_VmuConfirm_f(void);
void Menu_Size(menuFrameWork_t *menu);
void Menu_AddItem(menuFrameWork_t *menu, void *item);
menuSound_t SaveGame_Keydown(menuCommon_t *item, int key);
menuSound_t Card_Keydown(menuCommon_t *item, int key);

/* VMU confirm dialog (modal, reusable): pushes a menu with a
   question and YES/NO actions. YES runs cmd then pops. */
void UI_PushConfirm(const char *title, const char *question,
	const char *cmd);

/* Refresh VMU card/slot labels of a load/save menu (probes cards,
   hides disconnected, updates required-blocks header). Safe to
   call on any menu (no-op unless it has VMU items). */
void UI_VMURefreshMenu(menuFrameWork_t *menu);

/* Read-only cross-layer helpers (implemented server-side). */
int SV_VMURequiredBlocks(void);

// Widget Draw Functions
void Separator_Draw(menuCommon_t *s);
void Action_Draw(menuCommon_t *a);
void Slider_Draw(menuCommon_t *s);
void SpinControl_Draw(menuCommon_t *s);
void Field_Draw(menuCommon_t *f);
void Bitmap_Draw(menuCommon_t *b);
void Keybind_Draw(menuCommon_t *k);
void ModelPreview_Draw(menuCommon_t *m);
void ModelSkin_Draw(menuCommon_t *m);

color_t UI_ParseColor(const char *s);

// Widget Keydown Functions
menuSound_t Action_Keydown(menuCommon_t *item, int key);
menuSound_t Slider_Keydown(menuCommon_t *item, int key);
menuSound_t SpinControl_Keydown(menuCommon_t *item, int key);
menuSound_t Field_Keydown(menuCommon_t *item, int key);
menuSound_t Bitmap_Keydown(menuCommon_t *item, int key);
menuSound_t Keybind_Keydown(menuCommon_t *item, int key);
menuSound_t ModelSkin_Keydown(menuCommon_t *item, int key);

// Player model inventory (scanned from players/)
int UI_ScanPlayerModels(char ***out);
int UI_ScanModelSkins(const char *model, char ***out);
void UI_FreeNameList(char **list, int n);

#endif
