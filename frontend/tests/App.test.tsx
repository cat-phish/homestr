import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { App } from '@/App';
import { api, ApiError, clearToken, setToken } from '@/api/client';

vi.mock('@/components/Dashboard', () => ({ Dashboard: () => <main>Household dashboard</main> }));

const user = { id: 'u1', name: 'Ada', email: 'ada@example.com', role: 'admin' as const };

beforeEach(() => {
  vi.restoreAllMocks();
  clearToken();
});

describe('profile', () => {
  it('ignores a held Enter on app bar buttons', async () => {
    setToken('stored-token');
    vi.spyOn(api, 'me').mockResolvedValue(user);
    render(<App />);
    const profile = await screen.findByRole('button', { name: 'Profile' });

    expect(fireEvent.keyDown(profile, { key: 'Enter', repeat: true })).toBe(false);
  });

  it('opens the profile page from the app bar and returns to the dashboard', async () => {
    setToken('stored-token');
    vi.spyOn(api, 'me').mockResolvedValue(user);
    render(<App />);
    await screen.findByText('Household dashboard');

    await userEvent.click(screen.getByRole('button', { name: 'Profile' }));
    expect(screen.getByRole('heading', { name: 'Profile' })).toBeInTheDocument();
    expect(screen.queryByText('Household dashboard')).not.toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Dashboard' }));
    expect(await screen.findByText('Household dashboard')).toBeInTheDocument();
  });

  it('shows an edited email in the app bar and returns to sign-in once the account is deleted', async () => {
    setToken('stored-token');
    const member = { id: 'u2', name: 'Grace', email: 'grace@example.com', role: 'user' as const };
    vi.spyOn(api, 'me').mockResolvedValue(member);
    vi.spyOn(api, 'updateProfile').mockResolvedValue({ ...member, email: 'new@example.com' });
    vi.spyOn(api, 'deleteAccount').mockImplementation(() => {
      clearToken();
      window.dispatchEvent(new Event('homestr:unauthorized'));
      return Promise.resolve();
    });
    render(<App />);
    await userEvent.click(await screen.findByRole('button', { name: 'Profile' }));

    await userEvent.clear(screen.getByLabelText('Email'));
    await userEvent.type(screen.getByLabelText('Email'), 'new@example.com');
    await userEvent.type(screen.getByLabelText(/Current password \(needed/), 'member-password');
    await userEvent.click(screen.getByRole('button', { name: 'Save details' }));
    expect(await screen.findByText('new@example.com', { selector: 'span' })).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Delete account' }));
    await userEvent.type(screen.getByLabelText('Confirm with your password'), 'member-password');
    await userEvent.click(screen.getByRole('button', { name: 'Permanently delete my account' }));
    expect(await screen.findByRole('button', { name: 'Sign in' })).toBeInTheDocument();
  });
});

describe('registration', () => {
  it('switches between sign-in and registration and lands on the dashboard', async () => {
    const member = { id: 'u2', name: 'Grace', email: 'grace@example.com', role: 'user' as const };
    vi.spyOn(api, 'register').mockResolvedValue({ token: 'new-token', user: member });
    render(<App />);

    await userEvent.click(screen.getByRole('button', { name: 'Register' }));
    expect(screen.getByRole('heading', { name: 'Create an account' })).toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Back to sign in' }));
    expect(screen.getByRole('button', { name: 'Sign in' })).toBeInTheDocument();

    await userEvent.click(screen.getByRole('button', { name: 'Register' }));
    await userEvent.type(screen.getByLabelText('Name'), 'Grace');
    await userEvent.type(screen.getByLabelText('Email'), member.email);
    await userEvent.type(screen.getByLabelText('Password'), 'member-password');
    await userEvent.type(screen.getByLabelText('Confirm password'), 'member-password');
    await userEvent.click(screen.getByRole('button', { name: 'Create account' }));

    expect(await screen.findByText('Household dashboard')).toBeInTheDocument();
    expect(screen.getByText(member.email)).toBeInTheDocument();
  });
});

describe('session handling', () => {
  it('validates a stored token before rendering the dashboard', async () => {
    setToken('stored-token');
    let resolve!: (value: typeof user) => void;
    vi.spyOn(api, 'me').mockReturnValue(
      new Promise((done) => {
        resolve = done;
      }),
    );
    render(<App />);
    expect(screen.queryByText('Household dashboard')).not.toBeInTheDocument();
    act(() => {
      resolve(user);
    });
    await screen.findByText('Household dashboard');
    expect(screen.getByText('Household dashboard')).toBeInTheDocument();
    expect(screen.getByText(user.email)).toBeInTheDocument();
  });

  it('returns an invalid stored session to sign-in', async () => {
    setToken('invalid-token');
    vi.spyOn(api, 'me').mockRejectedValue(new ApiError(401, 'authentication required'));
    render(<App />);
    expect(await screen.findByRole('button', { name: 'Sign in' })).toBeInTheDocument();
    expect(screen.queryByText('Household dashboard')).not.toBeInTheDocument();
  });

  it('returns to sign-in when an active session is lost', async () => {
    setToken('stored-token');
    vi.spyOn(api, 'me').mockResolvedValue(user);
    render(<App />);
    await screen.findByText('Household dashboard');
    act(() => {
      window.dispatchEvent(new Event('homestr:unauthorized'));
    });
    expect(screen.getByRole('button', { name: 'Sign in' })).toBeInTheDocument();
  });

  it('keeps a temporary validation failure retryable', async () => {
    setToken('stored-token');
    const me = vi
      .spyOn(api, 'me')
      .mockRejectedValueOnce(new Error('offline'))
      .mockResolvedValue(user);
    render(<App />);
    await userEvent.click(await screen.findByRole('button', { name: 'Retry' }));
    await screen.findByText('Household dashboard');
    expect(me).toHaveBeenCalledTimes(2);
  });

  it('waits for server logout before ending the session', async () => {
    setToken('stored-token');
    vi.spyOn(api, 'me').mockResolvedValue(user);
    const logout = vi.spyOn(api, 'logout').mockResolvedValue();
    render(<App />);
    await userEvent.click(await screen.findByRole('button', { name: 'Sign out' }));
    await waitFor(() => expect(logout).toHaveBeenCalledOnce());
    expect(await screen.findByRole('button', { name: 'Sign in' })).toBeInTheDocument();
  });
});
