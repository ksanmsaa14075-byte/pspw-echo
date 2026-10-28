// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"net/http"
	"strconv"
	"strings"
)

// Admin = an account whose name is in ADMIN_ACCOUNTS. The dashboard signs in with the normal login.
func (a *API) isAdmin(acc Account) bool { return a.cfg.AdminAccounts[strings.ToLower(acc.Name)] }

func (a *API) adminRoutes(mux *http.ServeMux) {
	adm := func(h func(w http.ResponseWriter, r *http.Request, id uint32) error) http.HandlerFunc {
		return a.wrap(true, false, func(w http.ResponseWriter, r *http.Request, acc Account, _ string) error {
			if !a.isAdmin(acc) {
				return &apiError{http.StatusForbidden, "forbidden"}
			}
			var id uint32
			if v := r.PathValue("id"); v != "" {
				n, err := strconv.ParseUint(v, 10, 32)
				if err != nil {
					return &apiError{http.StatusNotFound, "no_account"}
				}
				id = uint32(n)
			}
			return h(w, r, id)
		})
	}
	mux.HandleFunc("GET /admin", func(w http.ResponseWriter, r *http.Request) {
		if len(a.cfg.AdminAccounts) == 0 {
			reply(w, http.StatusForbidden, map[string]string{"error": "forbidden"})
			return
		}
		serveHTML(w, adminHTML, adminCSP)
	})
	mux.HandleFunc("GET /v1/admin/accounts", adm(func(w http.ResponseWriter, r *http.Request, _ uint32) error {
		rows, err := a.auth.store.searchAccounts(r.URL.Query().Get("q"))
		if err != nil {
			return err
		}
		reply(w, 200, map[string]any{"accounts": rows})
		return nil
	}))
	mux.HandleFunc("POST /v1/admin/accounts/{id}/tag", adm(func(w http.ResponseWriter, r *http.Request, id uint32) error {
		var b struct{ Tag string }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		if !validTags[b.Tag] {
			return &apiError{http.StatusBadRequest, "bad_tag"}
		}
		ok, err := a.auth.store.setTag(id, b.Tag)
		if err != nil {
			return err
		}
		if !ok {
			return &apiError{http.StatusNotFound, "no_account"}
		}
		a.auth.dropCache()
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
	mux.HandleFunc("POST /v1/admin/accounts/{id}/ban", adm(func(w http.ResponseWriter, r *http.Request, id uint32) error {
		var b struct{ Banned bool }
		if err := readBody(w, r, &b); err != nil {
			return err
		}
		ok, err := a.auth.store.setBanned(id, b.Banned)
		if err != nil {
			return err
		}
		if !ok {
			return &apiError{http.StatusNotFound, "no_account"}
		}
		if b.Banned {
			a.hub.Leave(id)
		}
		a.auth.dropCache()
		reply(w, 200, map[string]bool{"ok": true})
		return nil
	}))
}
