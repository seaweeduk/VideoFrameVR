// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

//! OPAQUE client for a single pairing attempt on one TLS connection.
use opaque_ke::{ClientLogin, ClientLoginFinishParameters, CredentialResponse};
use rand::rngs::OsRng;
use std::panic::catch_unwind;

struct Suite;

impl opaque_ke::CipherSuite for Suite {
    type OprfCs = opaque_ke::Ristretto255;
    type KeyExchange = opaque_ke::TripleDh<opaque_ke::Ristretto255, sha2::Sha512>;
    type Ksf = opaque_ke::ksf::Identity;
}

pub struct Attempt {
    login: ClientLogin<Suite>,
    password: [u8; 6],
}

/// # Safety
/// The caller provides distinct buffers of the stated lengths and releases
/// the returned handle exactly once, with finish or cancel.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn relay_pair_start(
    password: *const [u8; 6],
    request: *mut [u8; 96],
) -> *mut Attempt {
    catch_unwind(|| {
        let password = unsafe { *password };
        if !password.iter().all(u8::is_ascii_digit) {
            return None;
        }
        let start = ClientLogin::start(&mut OsRng, &password).ok()?;
        unsafe { *request = start.message.serialize().as_slice().try_into().ok()? };
        Some(Box::into_raw(Box::new(Attempt {
            login: start.state,
            password,
        })))
    })
    .ok()
    .flatten()
    .unwrap_or(std::ptr::null_mut())
}

/// # Safety
/// Consumes a live start handle. The supplied buffers must be distinct and valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn relay_pair_finish(
    attempt: *mut Attempt,
    binding: *const [u8; 32],
    response: *const [u8; 320],
    proof: *mut [u8; 64],
) -> bool {
    catch_unwind(|| {
        let attempt = unsafe { Box::from_raw(attempt) };
        let params = ClientLoginFinishParameters {
            context: Some(unsafe { &*binding }),
            ..Default::default()
        };
        let response = CredentialResponse::deserialize(unsafe { &*response }).ok()?;
        let finish = attempt
            .login
            .finish(&mut OsRng, &attempt.password, response, params)
            .ok()?;
        unsafe { *proof = finish.message.serialize().as_slice().try_into().ok()? };
        Some(())
    })
    .ok()
    .flatten()
    .is_some()
}

/// # Safety
/// Consumes a live start handle.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn relay_pair_cancel(attempt: *mut Attempt) {
    drop(unsafe { Box::from_raw(attempt) });
}
